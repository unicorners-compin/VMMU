#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <immintrin.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <rte_malloc.h>
#include <rte_spinlock.h>

#include "runtime.h"

#define FC_RUNTIME_MAX_BLOCKS 4096
#define FC_RUNTIME_ALIGN 64ULL
#define FC_RUNTIME_MAX_REGIONS 1024
#define FC_RUNTIME_MAX_SESSIONS 256
#define FC_RUNTIME_REQ_WINDOW 1024
#define FC_RUNTIME_REQ_BITMAP_U64 (FC_RUNTIME_REQ_WINDOW / 64)
#define FC_RUNTIME_DOORBELL_SOCK_ENV "FC_DOORBELL_SOCK"
#define FC_RUNTIME_BITMAP_BLOCK_BITS (FC_RUNTIME_DATA_MAX * 8u)
#define FC_RUNTIME_BITMAP_BLOCK_BYTES FC_RUNTIME_DATA_MAX

typedef struct fc_runtime_block {
    uint64_t start;
    uint64_t size;
    uint8_t used;
} fc_runtime_block_t;

typedef struct fc_runtime_region {
    uint8_t used;
    uint8_t peer_ip[16];
    uint64_t vaddr;
    uint64_t size;
    uint32_t region_id;
    uint16_t generation;
    uint16_t total_chunks;
    uint16_t ack_window;
    uint16_t received_chunks;
    uint16_t expected_chunks;
    uint16_t highest_seen_chunk;
    uint8_t *bitmap;
    uint8_t doorbelled;
    uint8_t epoch_last_seen;
} fc_runtime_region_t;

typedef struct fc_runtime_session {
    uint8_t used;
    uint8_t peer_ip[16];
    uint16_t session_id;
    uint16_t reserved;
    uint32_t max_req_id;
    uint64_t bitmap[FC_RUNTIME_REQ_BITMAP_U64];
    uint64_t replay_total;
    rte_spinlock_t lock;
} fc_runtime_session_t;

static uint8_t *g_heap;
static uint64_t g_heap_bytes;
static uint64_t g_base_offset;
static int g_heap_from_rte = 0;
static fc_runtime_block_t g_blocks[FC_RUNTIME_MAX_BLOCKS];
static uint32_t g_block_num;

static fc_runtime_region_t g_regions[FC_RUNTIME_MAX_REGIONS];
static uint16_t g_region_generation[FC_RUNTIME_MAX_REGIONS];
static uint32_t g_next_region_id = 1;
static fc_runtime_session_t g_sessions[FC_RUNTIME_MAX_SESSIONS];
static int g_runtime_env_inited = 0;
static int g_skip_bitmap_track = 0;
static int g_skip_shadow_bitmap = 0;
static uint64_t g_req_total = 0;
static uint64_t g_replay_total = 0;
static uint64_t g_replay_by_opcode[FC_RUNTIME_OP_MAX + 1];
static uint64_t g_replay_late_total = 0;
static uint64_t g_replay_late_by_opcode[FC_RUNTIME_OP_MAX + 1];
static rte_spinlock_t g_sessions_create_lock;
static int g_sessions_lock_ready = 0;

static void session_slot_init(fc_runtime_session_t *s)
{
    if (!s)
        return;
    memset(s, 0, sizeof(*s));
    rte_spinlock_init(&s->lock);
}

static void sessions_table_init(void)
{
    uint32_t i;

    rte_spinlock_init(&g_sessions_create_lock);
    for (i = 0; i < FC_RUNTIME_MAX_SESSIONS; i++)
        session_slot_init(&g_sessions[i]);
    g_sessions_lock_ready = 1;
}

static uint64_t align_up_u64(uint64_t v, uint64_t align)
{
    return (v + align - 1) & ~(align - 1);
}

static void runtime_init_env_once(void)
{
    if (g_runtime_env_inited)
        return;
    g_skip_bitmap_track = getenv("FC_SKIP_BITMAP_TRACK") ? 1 : 0;
    g_skip_shadow_bitmap = getenv("FC_SKIP_SHADOW_BITMAP") ? 1 : 0;
    g_runtime_env_inited = 1;
}

static int blocks_insert(uint32_t idx, fc_runtime_block_t b)
{
    uint32_t i;

    if (g_block_num >= FC_RUNTIME_MAX_BLOCKS || idx > g_block_num)
        return -1;

    for (i = g_block_num; i > idx; i--)
        g_blocks[i] = g_blocks[i - 1];

    g_blocks[idx] = b;
    g_block_num++;
    return 0;
}

static void blocks_remove(uint32_t idx)
{
    uint32_t i;
    if (idx >= g_block_num)
        return;
    for (i = idx; i + 1 < g_block_num; i++)
        g_blocks[i] = g_blocks[i + 1];
    g_block_num--;
}

static void coalesce_neighbors(void)
{
    uint32_t i = 0;
    while (i + 1 < g_block_num) {
        fc_runtime_block_t *a = &g_blocks[i];
        fc_runtime_block_t *b = &g_blocks[i + 1];
        if (!a->used && !b->used && a->start + a->size == b->start) {
            a->size += b->size;
            blocks_remove(i + 1);
            continue;
        }
        i++;
    }
}

static int alloc_find_block(uint64_t req_size, uint64_t *out_vaddr)
{
    uint32_t i;
    uint64_t size = align_up_u64(req_size, FC_RUNTIME_ALIGN);

    if (size == 0)
        return FC_RUNTIME_EINVAL;

    for (i = 0; i < g_block_num; i++) {
        fc_runtime_block_t *b = &g_blocks[i];
        if (b->used || b->size < size)
            continue;

        if (b->size == size) {
            b->used = 1;
            *out_vaddr = b->start;
            return FC_RUNTIME_OK;
        }

        {
            fc_runtime_block_t used = {
                .start = b->start,
                .size = size,
                .used = 1,
            };
            uint64_t old_start = b->start;
            uint64_t old_size = b->size;
            if (g_block_num >= FC_RUNTIME_MAX_BLOCKS)
                return FC_RUNTIME_ENOMEM;
            b->start += size;
            b->size -= size;
            if (blocks_insert(i, used) != 0) {
                b->start = old_start;
                b->size = old_size;
                return FC_RUNTIME_ENOMEM;
            }
            *out_vaddr = used.start;
            return FC_RUNTIME_OK;
        }
    }

    return FC_RUNTIME_ENOMEM;
}

static int block_find_exact(uint64_t vaddr, uint32_t *out_idx)
{
    uint32_t i;
    for (i = 0; i < g_block_num; i++) {
        if (g_blocks[i].used && g_blocks[i].start == vaddr) {
            *out_idx = i;
            return FC_RUNTIME_OK;
        }
    }
    return FC_RUNTIME_ENOTFOUND;
}

static int block_find_range(uint64_t vaddr, uint64_t len, uint32_t *out_idx)
{
    uint32_t i;
    uint64_t end;

    if (len == 0)
        return FC_RUNTIME_EINVAL;

    if (vaddr > UINT64_MAX - len)
        return FC_RUNTIME_ERANGE;
    end = vaddr + len;

    for (i = 0; i < g_block_num; i++) {
        fc_runtime_block_t *b = &g_blocks[i];
        if (!b->used)
            continue;
        if (vaddr >= b->start && end <= b->start + b->size) {
            *out_idx = i;
            return FC_RUNTIME_OK;
        }
    }
    return FC_RUNTIME_ENOTFOUND;
}

static int vaddr_to_ptr(uint64_t vaddr, uint64_t len, uint8_t **out_ptr)
{
    uint64_t heap_pos;

    if (!g_heap || len == 0)
        return FC_RUNTIME_EINVAL;
    if (g_base_offset > UINT64_MAX - vaddr)
        return FC_RUNTIME_ERANGE;

    heap_pos = g_base_offset + vaddr;
    if (heap_pos > g_heap_bytes || len > g_heap_bytes - heap_pos)
        return FC_RUNTIME_ERANGE;

    *out_ptr = g_heap + heap_pos;
    return FC_RUNTIME_OK;
}

static uint32_t bitmap_bytes(uint16_t total_chunks)
{
    return (uint32_t)((total_chunks + 7u) / 8u);
}

static bool bitmap_test(const uint8_t *bitmap, uint16_t idx)
{
    return (bitmap[idx / 8u] & (uint8_t)(1u << (idx % 8u))) != 0;
}

static void bitmap_set(uint8_t *bitmap, uint16_t idx)
{
    bitmap[idx / 8u] |= (uint8_t)(1u << (idx % 8u));
}

static void req_bitmap_mark(uint64_t bitmap[FC_RUNTIME_REQ_BITMAP_U64], uint32_t back)
{
    bitmap[back / 64u] |= (1ULL << (back % 64u));
}

static bool req_bitmap_test(const uint64_t bitmap[FC_RUNTIME_REQ_BITMAP_U64], uint32_t back)
{
    return (bitmap[back / 64u] & (1ULL << (back % 64u))) != 0;
}

static void req_bitmap_shift_left(uint64_t bitmap[FC_RUNTIME_REQ_BITMAP_U64], uint32_t shift)
{
    uint32_t word_shift;
    uint32_t bit_shift;
    int i;

    if (shift >= FC_RUNTIME_REQ_WINDOW) {
        memset(bitmap, 0, FC_RUNTIME_REQ_BITMAP_U64 * sizeof(uint64_t));
        return;
    }

    if (shift == 0)
        return;

    word_shift = shift / 64u;
    bit_shift = shift % 64u;

    if (word_shift > 0) {
        for (i = FC_RUNTIME_REQ_BITMAP_U64 - 1; i >= 0; i--) {
            if ((uint32_t)i >= word_shift)
                bitmap[i] = bitmap[i - word_shift];
            else
                bitmap[i] = 0;
        }
    }

    if (bit_shift > 0) {
        for (i = FC_RUNTIME_REQ_BITMAP_U64 - 1; i > 0; i--) {
            bitmap[i] = (bitmap[i] << bit_shift) | (bitmap[i - 1] >> (64u - bit_shift));
        }
        bitmap[0] <<= bit_shift;
    }
}

static fc_runtime_session_t *session_get_or_create(const uint8_t peer_ip[16], uint16_t session_id)
{
    uint32_t i;

    for (i = 0; i < FC_RUNTIME_MAX_SESSIONS; i++) {
        fc_runtime_session_t *s = &g_sessions[i];
        if (s->used && s->session_id == session_id && memcmp(s->peer_ip, peer_ip, 16) == 0)
            return s;
    }

    rte_spinlock_lock(&g_sessions_create_lock);
    {
        fc_runtime_session_t *free_slot = NULL;
        for (i = 0; i < FC_RUNTIME_MAX_SESSIONS; i++) {
            fc_runtime_session_t *s = &g_sessions[i];
            if (s->used) {
                if (s->session_id == session_id && memcmp(s->peer_ip, peer_ip, 16) == 0) {
                    rte_spinlock_unlock(&g_sessions_create_lock);
                    return s;
                }
                continue;
            }
            if (!free_slot)
                free_slot = s;
        }
        if (!free_slot) {
            rte_spinlock_unlock(&g_sessions_create_lock);
            return NULL;
        }

        session_slot_init(free_slot);
        free_slot->used = 1;
        free_slot->session_id = session_id;
        memcpy(free_slot->peer_ip, peer_ip, 16);
        rte_spinlock_unlock(&g_sessions_create_lock);
        return free_slot;
    }
}

static void replay_record(fc_runtime_session_t *s, uint8_t opcode, int late)
{
    __atomic_add_fetch(&g_replay_total, 1, __ATOMIC_RELAXED);
    if (opcode <= FC_RUNTIME_OP_MAX)
        __atomic_add_fetch(&g_replay_by_opcode[opcode], 1, __ATOMIC_RELAXED);
    if (late) {
        __atomic_add_fetch(&g_replay_late_total, 1, __ATOMIC_RELAXED);
        if (opcode <= FC_RUNTIME_OP_MAX)
            __atomic_add_fetch(&g_replay_late_by_opcode[opcode], 1, __ATOMIC_RELAXED);
    }
    if (s)
        s->replay_total++;
}

static int session_accept_req(fc_runtime_session_t *s, uint8_t opcode, uint32_t req_id)
{
    uint32_t delta;
    uint32_t back;
    int status = FC_RUNTIME_OK;

    if (!s || req_id == 0)
        return FC_RUNTIME_EINVAL;
    rte_spinlock_lock(&s->lock);

    if (s->max_req_id == 0) {
        s->max_req_id = req_id;
        req_bitmap_mark(s->bitmap, 0);
        goto out;
    }

    if (req_id > s->max_req_id) {
        delta = req_id - s->max_req_id;
        req_bitmap_shift_left(s->bitmap, delta);
        s->max_req_id = req_id;
        req_bitmap_mark(s->bitmap, 0);
        goto out;
    }

    back = s->max_req_id - req_id;
    if (back >= FC_RUNTIME_REQ_WINDOW) {
        replay_record(s, opcode, 1);
        status = FC_RUNTIME_ELATE_REPLAY;
        goto out;
    }
    if (req_bitmap_test(s->bitmap, back)) {
        replay_record(s, opcode, 0);
        status = FC_RUNTIME_EREPLAY;
        goto out;
    }

    req_bitmap_mark(s->bitmap, back);
out:
    rte_spinlock_unlock(&s->lock);
    return status;
}

static void runtime_copy_1024(uint8_t *dst, const uint8_t *src)
{
#if defined(__AVX512F__)
    __m512i v0 = _mm512_loadu_si512((const void *)(src + 0));
    __m512i v1 = _mm512_loadu_si512((const void *)(src + 64));
    __m512i v2 = _mm512_loadu_si512((const void *)(src + 128));
    __m512i v3 = _mm512_loadu_si512((const void *)(src + 192));
    __m512i v4 = _mm512_loadu_si512((const void *)(src + 256));
    __m512i v5 = _mm512_loadu_si512((const void *)(src + 320));
    __m512i v6 = _mm512_loadu_si512((const void *)(src + 384));
    __m512i v7 = _mm512_loadu_si512((const void *)(src + 448));
    __m512i v8 = _mm512_loadu_si512((const void *)(src + 512));
    __m512i v9 = _mm512_loadu_si512((const void *)(src + 576));
    __m512i v10 = _mm512_loadu_si512((const void *)(src + 640));
    __m512i v11 = _mm512_loadu_si512((const void *)(src + 704));
    __m512i v12 = _mm512_loadu_si512((const void *)(src + 768));
    __m512i v13 = _mm512_loadu_si512((const void *)(src + 832));
    __m512i v14 = _mm512_loadu_si512((const void *)(src + 896));
    __m512i v15 = _mm512_loadu_si512((const void *)(src + 960));

    _mm512_storeu_si512((void *)(dst + 0), v0);
    _mm512_storeu_si512((void *)(dst + 64), v1);
    _mm512_storeu_si512((void *)(dst + 128), v2);
    _mm512_storeu_si512((void *)(dst + 192), v3);
    _mm512_storeu_si512((void *)(dst + 256), v4);
    _mm512_storeu_si512((void *)(dst + 320), v5);
    _mm512_storeu_si512((void *)(dst + 384), v6);
    _mm512_storeu_si512((void *)(dst + 448), v7);
    _mm512_storeu_si512((void *)(dst + 512), v8);
    _mm512_storeu_si512((void *)(dst + 576), v9);
    _mm512_storeu_si512((void *)(dst + 640), v10);
    _mm512_storeu_si512((void *)(dst + 704), v11);
    _mm512_storeu_si512((void *)(dst + 768), v12);
    _mm512_storeu_si512((void *)(dst + 832), v13);
    _mm512_storeu_si512((void *)(dst + 896), v14);
    _mm512_storeu_si512((void *)(dst + 960), v15);
#else
    memcpy(dst, src, 1024);
#endif
}

static uint16_t region_cumulative_ack(const fc_runtime_region_t *r)
{
    uint16_t i;
    if (!r || !r->bitmap)
        return 0;
    for (i = 0; i < r->total_chunks; i++) {
        if (!bitmap_test(r->bitmap, i))
            return i;
    }
    return r->total_chunks;
}

static uint16_t region_highest_seen(const fc_runtime_region_t *r)
{
    int i;
    if (!r || !r->bitmap || r->total_chunks == 0)
        return 0;
    for (i = (int)r->total_chunks - 1; i >= 0; i--) {
        if (bitmap_test(r->bitmap, (uint16_t)i))
            return (uint16_t)i;
    }
    return 0;
}

static uint16_t region_fill_sack_blocks(const fc_runtime_region_t *r,
                                        uint16_t start_chunk,
                                        struct fc_runtime_sack_block *blocks,
                                        uint16_t max_blocks)
{
    uint16_t i;
    uint16_t n = 0;

    if (!r || !r->bitmap || !blocks || max_blocks == 0)
        return 0;

    i = start_chunk;
    while (i < r->total_chunks && n < max_blocks) {
        uint16_t s;
        uint16_t e;
        while (i < r->total_chunks && !bitmap_test(r->bitmap, i))
            i++;
        if (i >= r->total_chunks)
            break;
        s = i;
        while (i + 1 < r->total_chunks && bitmap_test(r->bitmap, (uint16_t)(i + 1)))
            i++;
        e = i;
        blocks[n].start_chunk = htons(s);
        blocks[n].end_chunk = htons(e);
        n++;
        i++;
    }
    return n;
}

static uint16_t region_fill_missing_blocks_host(const fc_runtime_region_t *r,
                                                struct fc_runtime_sack_block *blocks,
                                                uint16_t max_blocks)
{
    uint16_t i;
    uint16_t n = 0;

    if (!r || !r->bitmap || !blocks || max_blocks == 0)
        return 0;

    i = 0;
    while (i < r->total_chunks && n < max_blocks) {
        uint16_t s;
        uint16_t e;
        while (i < r->total_chunks && bitmap_test(r->bitmap, i))
            i++;
        if (i >= r->total_chunks)
            break;
        s = i;
        while (i + 1 < r->total_chunks && !bitmap_test(r->bitmap, (uint16_t)(i + 1)))
            i++;
        e = i;
        blocks[n].start_chunk = s;
        blocks[n].end_chunk = e;
        n++;
        i++;
    }
    return n;
}

static uint16_t build_write_ack_ext(const fc_runtime_region_t *r, uint8_t *data)
{
    struct fc_runtime_ack_ext ext;
    uint16_t cum;
    uint16_t high;
    uint16_t n;
    uint16_t used_len;

    if (!r || !data)
        return 0;

    memset(&ext, 0, sizeof(ext));
    cum = region_cumulative_ack(r);
    high = region_highest_seen(r);

    ext.type = htons(FC_RUNTIME_ACK_EXT_TYPE_SACK);
    ext.cumulative_ack = htons(cum);
    ext.highest_seen = htons(high);
    n = region_fill_sack_blocks(r, cum, ext.blocks, FC_RUNTIME_MAX_SACK_BLOCKS);
    ext.nr_blocks = htons(n);

    used_len = (uint16_t)(8u + (uint16_t)(n * sizeof(struct fc_runtime_sack_block)));
    memcpy(data, &ext, used_len);
    return used_len;
}

static int update_shadow_bitmap(fc_runtime_region_t *r, uint32_t data_bytes,
                                uint16_t total_chunks, uint16_t chunk_id)
{
    uint64_t bitmap_base;
    uint64_t bitmap_bytes;
    uint32_t block_id;
    uint32_t bit_id;
    uint64_t shadow_off;
    uint8_t *shadow_ptr = NULL;

    if (!r || data_bytes == 0 || total_chunks == 0)
        return FC_RUNTIME_EINVAL;
    if (chunk_id >= total_chunks)
        return FC_RUNTIME_EINVAL;

    bitmap_base = align_up_u64((uint64_t)data_bytes, FC_RUNTIME_DATA_MAX);
    bitmap_bytes = (uint64_t)((total_chunks + FC_RUNTIME_BITMAP_BLOCK_BITS - 1u) /
                              FC_RUNTIME_BITMAP_BLOCK_BITS) * FC_RUNTIME_BITMAP_BLOCK_BYTES;
    if (bitmap_base > UINT64_MAX - bitmap_bytes)
        return FC_RUNTIME_ERANGE;
    if (bitmap_base + bitmap_bytes > r->size)
        return FC_RUNTIME_ENOSPACE;

    block_id = (uint32_t)chunk_id / FC_RUNTIME_BITMAP_BLOCK_BITS;
    bit_id = (uint32_t)chunk_id % FC_RUNTIME_BITMAP_BLOCK_BITS;
    shadow_off = bitmap_base + (uint64_t)block_id * FC_RUNTIME_BITMAP_BLOCK_BYTES;
    if (shadow_off + FC_RUNTIME_BITMAP_BLOCK_BYTES > r->size)
        return FC_RUNTIME_ERANGE;

    if (vaddr_to_ptr(r->vaddr + shadow_off, FC_RUNTIME_BITMAP_BLOCK_BYTES, &shadow_ptr) != FC_RUNTIME_OK)
        return FC_RUNTIME_ERANGE;

    shadow_ptr[bit_id / 8u] |= (uint8_t)(1u << (bit_id % 8u));
    return FC_RUNTIME_OK;
}

static void send_doorbell(const fc_runtime_region_t *r)
{
    const char *sock_path = getenv(FC_RUNTIME_DOORBELL_SOCK_ENV);
    struct sockaddr_un addr;
    int fd;
    char msg[160];
    int n;

    if (!sock_path || sock_path[0] == '\0')
        return;

    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return;

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);

    n = snprintf(msg, sizeof(msg),
                 "region_id=%u generation=%u vaddr=%lu size=%lu chunks=%u", 
                 r->region_id, r->generation,
                 (unsigned long)r->vaddr,
                 (unsigned long)r->size,
                 r->total_chunks);
    if (n > 0)
        (void)sendto(fd, msg, (size_t)n, 0, (struct sockaddr *)&addr, sizeof(addr));

    close(fd);
}

static int region_alloc(const uint8_t peer_ip[16], uint64_t vaddr, uint64_t size,
                        uint16_t total_chunks, uint16_t ack_window,
                        uint32_t *out_region_id, uint16_t *out_generation)
{
    uint32_t i;

    for (i = 0; i < FC_RUNTIME_MAX_REGIONS; i++) {
        fc_runtime_region_t *r = &g_regions[i];
        if (r->used)
            continue;

        memset(r, 0, sizeof(*r));
        r->used = 1;
        memcpy(r->peer_ip, peer_ip, 16);
        r->vaddr = vaddr;
        r->size = size;
        r->region_id = g_next_region_id++;
        if (g_next_region_id == 0)
            g_next_region_id = 1;

        g_region_generation[i]++;
        if (g_region_generation[i] == 0)
            g_region_generation[i] = 1;
        r->generation = g_region_generation[i];

        r->total_chunks = total_chunks;
        r->expected_chunks = total_chunks;
        r->highest_seen_chunk = 0;
        r->ack_window = ack_window == 0 ? 64 : ack_window;
        if (total_chunks > 0) {
            r->bitmap = rte_zmalloc("fc_rt_bitmap", bitmap_bytes(total_chunks), FC_RUNTIME_ALIGN);
            if (!r->bitmap) {
                memset(r, 0, sizeof(*r));
                return FC_RUNTIME_ENOMEM;
            }
        }

        *out_region_id = r->region_id;
        *out_generation = r->generation;
        return FC_RUNTIME_OK;
    }
    return FC_RUNTIME_ENOMEM;
}

static int region_find_checked(uint32_t region_id, uint16_t generation, fc_runtime_region_t **out)
{
    uint32_t i;
    fc_runtime_region_t *id_match = NULL;

    if (!out)
        return FC_RUNTIME_EINVAL;
    *out = NULL;

    for (i = 0; i < FC_RUNTIME_MAX_REGIONS; i++) {
        fc_runtime_region_t *r = &g_regions[i];
        if (!r->used || r->region_id != region_id)
            continue;
        id_match = r;
        break;
    }
    if (!id_match)
        return FC_RUNTIME_ENOTFOUND;
    if (id_match->generation == generation) {
        *out = id_match;
        return FC_RUNTIME_OK;
    }
    if (generation < id_match->generation)
        return FC_RUNTIME_ELATE_REPLAY;
    return FC_RUNTIME_EINVAL;
}

static void region_release(fc_runtime_region_t *r)
{
    if (!r)
        return;
    if (r->bitmap)
        rte_free(r->bitmap);
    memset(r, 0, sizeof(*r));
}

static void hdr_ntoh(struct fc_runtime_hdr *h)
{
    h->magic = ntohl(h->magic);
    h->flags = ntohs(h->flags);
    h->req_id = ntohl(h->req_id);
    h->status = ntohl(h->status);
    h->vaddr = be64toh(h->vaddr);
    h->offset = ntohl(h->offset);
    h->size = ntohl(h->size);
    h->region_id = ntohl(h->region_id);
    h->generation = ntohs(h->generation);
    h->chunk_id = ntohs(h->chunk_id);
    h->total_chunks = ntohs(h->total_chunks);
    h->data_len = ntohs(h->data_len);
    h->ack_window = ntohs(h->ack_window);
    h->session_id = ntohs(h->session_id);
}

static void hdr_hton(struct fc_runtime_hdr *h)
{
    h->magic = htonl(h->magic);
    h->flags = htons(h->flags);
    h->req_id = htonl(h->req_id);
    h->status = htonl(h->status);
    h->vaddr = htobe64(h->vaddr);
    h->offset = htonl(h->offset);
    h->size = htonl(h->size);
    h->region_id = htonl(h->region_id);
    h->generation = htons(h->generation);
    h->chunk_id = htons(h->chunk_id);
    h->total_chunks = htons(h->total_chunks);
    h->data_len = htons(h->data_len);
    h->ack_window = htons(h->ack_window);
    h->session_id = htons(h->session_id);
}

static int validate_remote_malloc_req(const struct fc_runtime_hdr *h)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    if ((h->flags & FC_RUNTIME_F_ACK) == 0)
        return FC_RUNTIME_EINVAL;
    if (h->size == 0 || h->data_len != 0)
        return FC_RUNTIME_EINVAL;
    if (h->vaddr != 0 || h->offset != 0 || h->region_id != 0 || h->generation != 0 ||
        h->chunk_id != 0 || h->total_chunks != 0)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_write_req(const struct fc_runtime_hdr *h)
{
    uint32_t expected_offset;

    if (!h)
        return FC_RUNTIME_EINVAL;
    if (h->region_id == 0 || h->generation == 0)
        return FC_RUNTIME_EINVAL;
    if (h->size == 0 || h->total_chunks == 0)
        return FC_RUNTIME_EINVAL;
    if (h->data_len == 0 || h->data_len > FC_RUNTIME_DATA_MAX)
        return FC_RUNTIME_EINVAL;
    if (h->chunk_id >= h->total_chunks)
        return FC_RUNTIME_EINVAL;

    expected_offset = (uint32_t)h->chunk_id * FC_RUNTIME_DATA_MAX;
    if (h->offset != expected_offset)
        return FC_RUNTIME_EINVAL;

    if (h->chunk_id + 1u < h->total_chunks) {
        if (h->data_len != FC_RUNTIME_DATA_MAX)
            return FC_RUNTIME_EINVAL;
    } else if (h->data_len > FC_RUNTIME_DATA_MAX) {
        return FC_RUNTIME_EINVAL;
    }
    if (h->offset + h->data_len < h->offset)
        return FC_RUNTIME_EINVAL;
    if (h->offset + h->data_len == 0)
        return FC_RUNTIME_EINVAL;
    if (h->size != 0 && h->offset + h->data_len > h->size)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_read_req(const struct fc_runtime_hdr *h)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    if ((h->flags & FC_RUNTIME_F_ACK) == 0)
        return FC_RUNTIME_EINVAL;
    if (h->region_id == 0 || h->generation == 0)
        return FC_RUNTIME_EINVAL;
    if (h->size == 0 || h->size > FC_RUNTIME_DATA_MAX || h->data_len != 0)
        return FC_RUNTIME_EINVAL;
    if (h->total_chunks != 0 || h->chunk_id != 0)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_free_req(const struct fc_runtime_hdr *h)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    if ((h->flags & FC_RUNTIME_F_ACK) == 0)
        return FC_RUNTIME_EINVAL;
    if (h->region_id == 0 || h->generation == 0)
        return FC_RUNTIME_EINVAL;
    if (h->data_len != 0)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_commit_req(const struct fc_runtime_hdr *h)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    if ((h->flags & FC_RUNTIME_F_ACK) == 0)
        return FC_RUNTIME_EINVAL;
    if (h->region_id == 0 || h->generation == 0 || h->size == 0)
        return FC_RUNTIME_EINVAL;
    if (h->data_len != 0)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_query_req(const struct fc_runtime_hdr *h)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    if ((h->flags & FC_RUNTIME_F_ACK) == 0)
        return FC_RUNTIME_EINVAL;
    if (h->region_id == 0 || h->generation == 0 || h->size == 0)
        return FC_RUNTIME_EINVAL;
    if (h->data_len != 0 || h->offset != 0 || h->chunk_id != 0 || h->total_chunks != 0)
        return FC_RUNTIME_EINVAL;
    return FC_RUNTIME_OK;
}

static int validate_opcode_req(const struct fc_runtime_hdr *h)
{
    switch (h->opcode) {
    case FC_RUNTIME_OP_REMOTE_MALLOC:
        return validate_remote_malloc_req(h);
    case FC_RUNTIME_OP_WRITE:
        return validate_write_req(h);
    case FC_RUNTIME_OP_WRITE_UNRELIABLE:
        return validate_write_req(h);
    case FC_RUNTIME_OP_READ:
        return validate_read_req(h);
    case FC_RUNTIME_OP_FREE:
        return validate_free_req(h);
    case FC_RUNTIME_OP_COMMIT:
        return validate_commit_req(h);
    case FC_RUNTIME_OP_QUERY:
        return validate_query_req(h);
    default:
        return FC_RUNTIME_EUNSUPPORTED;
    }
}

int fc_runtime_init(size_t heap_bytes, uint64_t base_offset)
{
    uint32_t i;

    if (heap_bytes == 0 || base_offset >= heap_bytes)
        return -1;

    g_heap = rte_zmalloc("fc_runtime_heap", heap_bytes, FC_RUNTIME_ALIGN);
    if (g_heap) {
        g_heap_from_rte = 1;
    } else {
        g_heap = (uint8_t *)calloc(1, heap_bytes);
        if (!g_heap)
            return -1;
        g_heap_from_rte = 0;
    }

    g_heap_bytes = heap_bytes;
    g_base_offset = base_offset;

    memset(g_blocks, 0, sizeof(g_blocks));
    g_block_num = 1;
    g_blocks[0].start = 0;
    g_blocks[0].size = heap_bytes - base_offset;
    g_blocks[0].used = 0;

    memset(g_regions, 0, sizeof(g_regions));
    for (i = 0; i < FC_RUNTIME_MAX_REGIONS; i++)
        g_regions[i].generation = 1;
    sessions_table_init();
    g_req_total = 0;
    g_replay_total = 0;
    memset(g_replay_by_opcode, 0, sizeof(g_replay_by_opcode));
    g_replay_late_total = 0;
    memset(g_replay_late_by_opcode, 0, sizeof(g_replay_late_by_opcode));

    return 0;
}

void fc_runtime_fini(void)
{
    uint32_t i;
    for (i = 0; i < FC_RUNTIME_MAX_REGIONS; i++) {
        if (g_regions[i].used)
            region_release(&g_regions[i]);
    }

    if (g_heap) {
        if (g_heap_from_rte)
            rte_free(g_heap);
        else
            free(g_heap);
    }
    g_heap = NULL;
    g_heap_bytes = 0;
    g_base_offset = 0;
    g_heap_from_rte = 0;
    g_block_num = 0;
    sessions_table_init();
    g_req_total = 0;
    g_replay_total = 0;
    memset(g_replay_by_opcode, 0, sizeof(g_replay_by_opcode));
    g_replay_late_total = 0;
    memset(g_replay_late_by_opcode, 0, sizeof(g_replay_late_by_opcode));
}

bool fc_runtime_is_packet(const uint8_t *payload, uint16_t payload_len)
{
    struct fc_runtime_hdr h;

    if (!payload || payload_len != FC_RUNTIME_PAYLOAD_LEN)
        return false;

    memcpy(&h, payload, sizeof(h));
    hdr_ntoh(&h);

    return (h.magic == FC_RUNTIME_MAGIC && h.version == FC_RUNTIME_VERSION);
}

int fc_runtime_handle(uint8_t *payload, uint16_t payload_len)
{
    struct fc_runtime_hdr h;
    uint8_t *data;
    uint8_t *mem_ptr;
    uint32_t blk_idx;
    fc_runtime_region_t *r;
    uint64_t write_pos;
    int send_ack = 0;

    if (!payload || payload_len != FC_RUNTIME_PAYLOAD_LEN)
        return 0;

    memcpy(&h, payload, sizeof(h));
    hdr_ntoh(&h);
    data = payload + FC_RUNTIME_HDR_LEN;

    if (h.magic != FC_RUNTIME_MAGIC || h.version != FC_RUNTIME_VERSION)
        return 0;
    runtime_init_env_once();

    h.status = FC_RUNTIME_OK;
    if (h.session_id == 0) {
        h.status = FC_RUNTIME_EINVAL;
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        goto out_reply;
    }

    {
        fc_runtime_session_t *sess = session_get_or_create(h.peer_ip, h.session_id);
        __atomic_add_fetch(&g_req_total, 1, __ATOMIC_RELAXED);
        if (!sess) {
            h.status = FC_RUNTIME_ENOSPACE;
            h.flags |= FC_RUNTIME_F_ACK;
            send_ack = 1;
            goto out_reply;
        }
        h.status = session_accept_req(sess, h.opcode, h.req_id);
        if (h.status != FC_RUNTIME_OK) {
            h.flags |= FC_RUNTIME_F_ACK;
            send_ack = 1;
            goto out_reply;
        }
    }

    h.status = validate_opcode_req(&h);
    if (h.status != FC_RUNTIME_OK) {
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        goto out_reply;
    }

    switch (h.opcode) {
    case FC_RUNTIME_OP_REMOTE_MALLOC: {
        uint64_t req_size = h.size;
        uint64_t out_vaddr = 0;
        uint32_t region_id = 0;
        uint16_t generation = 0;
        uint16_t total_chunks;

        if (req_size == 0) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = 1;
            break;
        }

        h.status = alloc_find_block(req_size, &out_vaddr);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }

        total_chunks = (uint16_t)((req_size + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
        h.status = region_alloc(h.peer_ip, out_vaddr, req_size, total_chunks, h.ack_window,
                                &region_id, &generation);
        if (h.status != FC_RUNTIME_OK) {
            (void)block_find_exact(out_vaddr, &blk_idx);
            g_blocks[blk_idx].used = 0;
            coalesce_neighbors();
            send_ack = 1;
            break;
        }

        h.vaddr = out_vaddr;
        h.offset = 0;
        h.size = (uint32_t)req_size;
        h.region_id = region_id;
        h.generation = generation;
        h.total_chunks = total_chunks;
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        break;
    }

    case FC_RUNTIME_OP_WRITE:
    case FC_RUNTIME_OP_WRITE_UNRELIABLE:
        h.status = region_find_checked(h.region_id, h.generation, &r);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = (h.opcode == FC_RUNTIME_OP_WRITE) ? 1 : 0;
            break;
        }
        if (memcmp(r->peer_ip, h.peer_ip, 16) != 0 || r->vaddr != h.vaddr ||
            (h.opcode == FC_RUNTIME_OP_WRITE && r->size != h.size) ||
            (h.opcode == FC_RUNTIME_OP_WRITE_UNRELIABLE && h.size > r->size)) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = (h.opcode == FC_RUNTIME_OP_WRITE) ? 1 : 0;
            break;
        }
        if (h.opcode == FC_RUNTIME_OP_WRITE) {
            if ((h.total_chunks != 0 && h.total_chunks != r->total_chunks) ||
                (h.ack_window != 0 && h.ack_window != r->ack_window)) {
                h.status = FC_RUNTIME_EINVAL;
                send_ack = 1;
                break;
            }
        } else {
            if (h.total_chunks == 0 || h.total_chunks > r->total_chunks) {
                h.status = FC_RUNTIME_EINVAL;
                send_ack = 0;
                break;
            }
            r->total_chunks = h.total_chunks;
            r->expected_chunks = h.total_chunks;
            if (h.ack_window != 0)
                r->ack_window = h.ack_window;
        }
        if (h.offset > r->size || h.data_len > r->size - h.offset) {
            h.status = FC_RUNTIME_ERANGE;
            send_ack = (h.opcode == FC_RUNTIME_OP_WRITE) ? 1 : 0;
            break;
        }

        h.status = block_find_range(h.vaddr, h.offset + h.data_len, &blk_idx);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = (h.opcode == FC_RUNTIME_OP_WRITE) ? 1 : 0;
            break;
        }

        write_pos = h.vaddr + h.offset;
        h.status = vaddr_to_ptr(write_pos, h.data_len, &mem_ptr);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = (h.opcode == FC_RUNTIME_OP_WRITE) ? 1 : 0;
            break;
        }

        if (h.data_len == FC_RUNTIME_DATA_MAX)
            runtime_copy_1024(mem_ptr, data);
        else
            memcpy(mem_ptr, data, h.data_len);

        if (!g_skip_bitmap_track &&
            r->bitmap && h.chunk_id < r->total_chunks && !bitmap_test(r->bitmap, h.chunk_id)) {
            bitmap_set(r->bitmap, h.chunk_id);
            r->received_chunks++;
        }
        if (h.chunk_id > r->highest_seen_chunk)
            r->highest_seen_chunk = h.chunk_id;
        if ((h.flags & FC_RUNTIME_F_EPOCH_LAST) != 0 ||
            (r->expected_chunks != 0 && h.chunk_id + 1u >= r->expected_chunks)) {
            r->epoch_last_seen = 1;
        }
        if (!g_skip_shadow_bitmap && h.opcode == FC_RUNTIME_OP_WRITE_UNRELIABLE) {
            int bm_err = update_shadow_bitmap(r, h.size, h.total_chunks, h.chunk_id);
            if (bm_err != FC_RUNTIME_OK)
                h.status = bm_err;
        }

        if (h.opcode == FC_RUNTIME_OP_WRITE && (h.flags & FC_RUNTIME_F_ACK) != 0)
            send_ack = 1;

        if (h.opcode == FC_RUNTIME_OP_WRITE &&
            r->total_chunks != 0 && r->received_chunks >= r->total_chunks) {
            h.flags |= FC_RUNTIME_F_COMPLETE;
            send_ack = 1;
            if (!r->doorbelled) {
                send_doorbell(r);
                r->doorbelled = 1;
            }
        } else if (h.opcode == FC_RUNTIME_OP_WRITE &&
                   r->ack_window != 0 &&
                   ((h.chunk_id + 1u) % r->ack_window == 0u)) {
            h.flags |= FC_RUNTIME_F_ACK;
            send_ack = 1;
        }

        h.size = r->size;
        h.total_chunks = r->total_chunks;
        if (h.opcode == FC_RUNTIME_OP_WRITE && send_ack) {
            memset(data, 0, FC_RUNTIME_DATA_MAX);
            h.data_len = build_write_ack_ext(r, data);
        } else {
            h.data_len = 0;
        }
        break;

    case FC_RUNTIME_OP_READ:
        h.status = region_find_checked(h.region_id, h.generation, &r);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }
        if (memcmp(r->peer_ip, h.peer_ip, 16) != 0 || r->vaddr != h.vaddr) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = 1;
            break;
        }
        if (h.offset > r->size || h.size > r->size - h.offset) {
            h.status = FC_RUNTIME_ERANGE;
            send_ack = 1;
            break;
        }

        h.status = block_find_range(h.vaddr, h.offset + h.size, &blk_idx);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }

        h.status = vaddr_to_ptr(h.vaddr + h.offset, h.size, &mem_ptr);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }

        memcpy(data, mem_ptr, h.size);
        h.data_len = (uint16_t)h.size;
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        break;

    case FC_RUNTIME_OP_COMMIT: {
        uint16_t contiguous;
        uint16_t highest;
        h.status = region_find_checked(h.region_id, h.generation, &r);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }
        if (memcmp(r->peer_ip, h.peer_ip, 16) != 0 || r->vaddr != h.vaddr || h.size != r->size) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = 1;
            break;
        }
        contiguous = region_cumulative_ack(r);
        highest = r->highest_seen_chunk;
        if (h.chunk_id >= r->total_chunks || h.chunk_id + 1u > contiguous)
            h.status = FC_RUNTIME_ERANGE;
        h.offset = contiguous;
        h.chunk_id = highest;
        h.total_chunks = r->total_chunks;
        h.ack_window = r->received_chunks;
        h.size = (uint32_t)r->size;
        if (r->total_chunks != 0 && contiguous >= r->total_chunks && !r->doorbelled) {
            send_doorbell(r);
            r->doorbelled = 1;
        }
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        break;
    }

    case FC_RUNTIME_OP_QUERY: {
        uint16_t contiguous;
        uint16_t highest;
        h.status = region_find_checked(h.region_id, h.generation, &r);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }
        if (memcmp(r->peer_ip, h.peer_ip, 16) != 0 || r->vaddr != h.vaddr || h.size != r->size) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = 1;
            break;
        }
        contiguous = region_cumulative_ack(r);
        highest = r->highest_seen_chunk;
        h.offset = contiguous;
        h.chunk_id = highest;
        h.total_chunks = r->total_chunks;
        h.ack_window = r->received_chunks;
        h.size = (uint32_t)r->size;
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        break;
    }

    case FC_RUNTIME_OP_FREE:
        h.status = region_find_checked(h.region_id, h.generation, &r);
        if (h.status != FC_RUNTIME_OK) {
            send_ack = 1;
            break;
        }
        if (memcmp(r->peer_ip, h.peer_ip, 16) != 0 || r->vaddr != h.vaddr || h.size != r->size) {
            h.status = FC_RUNTIME_EINVAL;
            send_ack = 1;
            break;
        }
        h.status = block_find_exact(h.vaddr, &blk_idx);
        if (h.status == FC_RUNTIME_OK) {
            g_blocks[blk_idx].used = 0;
            coalesce_neighbors();
            region_release(r);
        }
        h.flags |= FC_RUNTIME_F_ACK;
        send_ack = 1;
        break;

    default:
        h.status = FC_RUNTIME_EUNSUPPORTED;
        send_ack = 1;
        break;
    }

out_reply:
    {
        struct fc_runtime_hdr out = h;
        hdr_hton(&out);
        memcpy(payload, &out, sizeof(out));
    }

    return send_ack ? 1 : 0;
}

int fc_runtime_ctrl_commit(uint32_t region_id, uint16_t generation, uint16_t end_chunk,
                           struct fc_runtime_ctrl_result *out)
{
    fc_runtime_region_t *r;
    uint16_t contiguous;
    if (!out)
        return FC_RUNTIME_EINVAL;
    memset(out, 0, sizeof(*out));
    {
        int find_status = region_find_checked(region_id, generation, &r);
        if (find_status != FC_RUNTIME_OK)
            return find_status;
    }

    contiguous = region_cumulative_ack(r);
    if (end_chunk >= r->total_chunks || end_chunk + 1u > contiguous)
        return FC_RUNTIME_ERANGE;
    out->contiguous_chunks = contiguous;
    out->highest_seen_chunk = r->highest_seen_chunk;
    out->total_chunks = r->total_chunks;
    out->received_chunks = r->received_chunks;
    out->region_size = (uint32_t)r->size;
    out->missing_nr = region_fill_missing_blocks_host(r, out->missing, FC_RUNTIME_CTRL_MAX_MISSING_BLOCKS);
    if (r->total_chunks != 0 && contiguous >= r->total_chunks && !r->doorbelled) {
        send_doorbell(r);
        r->doorbelled = 1;
    }
    return FC_RUNTIME_OK;
}

int fc_runtime_ctrl_query(uint32_t region_id, uint16_t generation,
                          struct fc_runtime_ctrl_result *out)
{
    fc_runtime_region_t *r;
    uint16_t contiguous;
    if (!out)
        return FC_RUNTIME_EINVAL;
    memset(out, 0, sizeof(*out));
    {
        int find_status = region_find_checked(region_id, generation, &r);
        if (find_status != FC_RUNTIME_OK)
            return find_status;
    }

    contiguous = region_cumulative_ack(r);
    out->contiguous_chunks = contiguous;
    out->highest_seen_chunk = r->highest_seen_chunk;
    out->total_chunks = r->total_chunks;
    out->received_chunks = r->received_chunks;
    out->region_size = (uint32_t)r->size;
    out->missing_nr = region_fill_missing_blocks_host(r, out->missing, FC_RUNTIME_CTRL_MAX_MISSING_BLOCKS);
    return FC_RUNTIME_OK;
}

void fc_runtime_get_stats(struct fc_runtime_stats *out)
{
    uint32_t i;
    uint64_t max_replay = 0;
    uint16_t max_sid = 0;
    uint64_t sess_used = 0;
    uint64_t sess_replay = 0;

    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->req_total = __atomic_load_n(&g_req_total, __ATOMIC_RELAXED);
    out->replay_total = __atomic_load_n(&g_replay_total, __ATOMIC_RELAXED);
    for (i = 0; i <= FC_RUNTIME_OP_MAX; i++)
        out->replay_by_opcode[i] = __atomic_load_n(&g_replay_by_opcode[i], __ATOMIC_RELAXED);
    out->replay_late_total = __atomic_load_n(&g_replay_late_total, __ATOMIC_RELAXED);
    for (i = 0; i <= FC_RUNTIME_OP_MAX; i++)
        out->replay_late_by_opcode[i] = __atomic_load_n(&g_replay_late_by_opcode[i], __ATOMIC_RELAXED);

    for (i = 0; i < FC_RUNTIME_MAX_SESSIONS; i++) {
        fc_runtime_session_t *s = &g_sessions[i];
        uint64_t s_replay_total = 0;
        uint16_t s_id = 0;

        if (!s->used)
            continue;
        if (g_sessions_lock_ready)
            rte_spinlock_lock(&s->lock);
        s_replay_total = s->replay_total;
        s_id = s->session_id;
        if (g_sessions_lock_ready)
            rte_spinlock_unlock(&s->lock);
        sess_used++;
        if (s_replay_total > 0)
            sess_replay++;
        if (s_replay_total > max_replay) {
            max_replay = s_replay_total;
            max_sid = s_id;
        }
    }
    out->session_used = sess_used;
    out->session_with_replay = sess_replay;
    out->max_replay_session_id = max_sid;
    out->max_replay_session_count = max_replay;
}

void fc_runtime_reset_stats(void)
{
    uint32_t i;
    __atomic_store_n(&g_req_total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_replay_total, 0, __ATOMIC_RELAXED);
    for (i = 0; i <= FC_RUNTIME_OP_MAX; i++)
        __atomic_store_n(&g_replay_by_opcode[i], 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_replay_late_total, 0, __ATOMIC_RELAXED);
    for (i = 0; i <= FC_RUNTIME_OP_MAX; i++)
        __atomic_store_n(&g_replay_late_by_opcode[i], 0, __ATOMIC_RELAXED);
    for (i = 0; i < FC_RUNTIME_MAX_SESSIONS; i++) {
        if (g_sessions_lock_ready)
            rte_spinlock_lock(&g_sessions[i].lock);
        g_sessions[i].replay_total = 0;
        if (g_sessions_lock_ready)
            rte_spinlock_unlock(&g_sessions[i].lock);
    }
}
