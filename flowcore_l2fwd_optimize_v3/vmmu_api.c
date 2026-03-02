#include "vmmu_api.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "runtime_dpdk_transport.h"

#define VMMU_MAX_SLOTS 128u
#define VMMU_MAX_PEERS 64u

struct vmmu_peer {
    uint8_t used;
    vmmu_ipv6_token_t token64;
    uint8_t peer_ip[16];
};

struct vmmu_slot {
    uint8_t used;
    vmmu_ptr_t ptr;
    struct fc_runtime_remote_mem mem;
};

struct vmmu_handle {
    struct fc_runtime_client client;
    vmmu_ipv6_token_t default_token64;
    uint16_t ack_window;
    uint32_t next_epoch_id;
    struct vmmu_peer peers[VMMU_MAX_PEERS];
    struct vmmu_slot slots[VMMU_MAX_SLOTS];
};

static struct vmmu_peer *find_peer(vmmu_handle_t *h, vmmu_ipv6_token_t token64)
{
    uint32_t i;
    if (!h)
        return NULL;
    for (i = 0; i < VMMU_MAX_PEERS; i++) {
        struct vmmu_peer *p = &h->peers[i];
        if (!p->used)
            continue;
        if (p->token64 == token64)
            return p;
    }
    return NULL;
}

static struct vmmu_peer *alloc_peer(vmmu_handle_t *h)
{
    uint32_t i;
    if (!h)
        return NULL;
    for (i = 0; i < VMMU_MAX_PEERS; i++) {
        if (!h->peers[i].used)
            return &h->peers[i];
    }
    return NULL;
}

static struct vmmu_slot *find_slot(vmmu_handle_t *h, vmmu_ptr_t ptr)
{
    uint32_t i;
    if (!h)
        return NULL;
    for (i = 0; i < VMMU_MAX_SLOTS; i++) {
        struct vmmu_slot *s = &h->slots[i];
        if (!s->used)
            continue;
        if (s->ptr.hi == ptr.hi && s->ptr.lo == ptr.lo)
            return s;
    }
    return NULL;
}

static struct vmmu_slot *alloc_slot(vmmu_handle_t *h)
{
    uint32_t i;
    if (!h)
        return NULL;
    for (i = 0; i < VMMU_MAX_SLOTS; i++) {
        if (!h->slots[i].used)
            return &h->slots[i];
    }
    return NULL;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

vmmu_handle_t *vmmu_open(fc_runtime_exchange_fn fn,
                         void *arg,
                         const uint8_t peer_ip[16],
                         vmmu_ipv6_token_t token64,
                         uint16_t session_id,
                         uint16_t ack_window,
                         uint32_t timeout_ms)
{
    vmmu_handle_t *h;
    int err;

    if (!fn || !peer_ip || session_id == 0)
        return NULL;

    h = (vmmu_handle_t *)calloc(1, sizeof(*h));
    if (!h)
        return NULL;

    h->default_token64 = token64;
    h->ack_window = ack_window == 0 ? 64 : ack_window;
    h->next_epoch_id = 1;

    err = fc_runtime_client_init(&h->client, fn, arg, timeout_ms);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }
    err = fc_runtime_client_set_session(&h->client, session_id);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }

    err = vmmu_bind_peer(h, token64, peer_ip);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }

    return h;
}

vmmu_handle_t *vmmu_open_dpdk(struct fc_runtime_dpdk_transport *dpdk,
                              const uint8_t peer_ip[16],
                              vmmu_ipv6_token_t token64,
                              uint16_t session_id,
                              uint16_t ack_window,
                              uint32_t timeout_ms)
{
    vmmu_handle_t *h;
    int err;

    if (!dpdk || !peer_ip || session_id == 0)
        return NULL;

    h = (vmmu_handle_t *)calloc(1, sizeof(*h));
    if (!h)
        return NULL;

    h->default_token64 = token64;
    h->ack_window = ack_window == 0 ? 64 : ack_window;
    h->next_epoch_id = 1;

    err = fc_runtime_client_init_dpdk(&h->client, dpdk, timeout_ms);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }
    err = fc_runtime_client_set_session(&h->client, session_id);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }

    err = vmmu_bind_peer(h, token64, peer_ip);
    if (err != FC_RUNTIME_OK) {
        free(h);
        return NULL;
    }

    return h;
}

void vmmu_close(vmmu_handle_t *h)
{
    uint32_t i;
    if (!h)
        return;
    for (i = 0; i < VMMU_MAX_SLOTS; i++) {
        if (h->slots[i].used)
            (void)fc_runtime_client_remote_free(&h->client, &h->slots[i].mem);
    }
    free(h);
}

int vmmu_malloc(vmmu_handle_t *h, uint32_t bytes, vmmu_ptr_t *out_ptr)
{
    if (!h)
        return FC_RUNTIME_EINVAL;
    return vmmu_malloc_on(h, h->default_token64, bytes, out_ptr);
}

int vmmu_bind_peer(vmmu_handle_t *h, vmmu_ipv6_token_t token64, const uint8_t peer_ip[16])
{
    struct vmmu_peer *p;
    if (!h || !peer_ip)
        return FC_RUNTIME_EINVAL;
    p = find_peer(h, token64);
    if (p) {
        memcpy(p->peer_ip, peer_ip, 16);
        return FC_RUNTIME_OK;
    }
    p = alloc_peer(h);
    if (!p)
        return FC_RUNTIME_ENOSPACE;
    memset(p, 0, sizeof(*p));
    p->used = 1;
    p->token64 = token64;
    memcpy(p->peer_ip, peer_ip, 16);
    return FC_RUNTIME_OK;
}

int vmmu_malloc_on(vmmu_handle_t *h, vmmu_ipv6_token_t token64, uint32_t bytes, vmmu_ptr_t *out_ptr)
{
    struct vmmu_slot *slot;
    struct vmmu_peer *peer;
    int err;

    if (!h || !out_ptr || bytes == 0)
        return FC_RUNTIME_EINVAL;
    peer = find_peer(h, token64);
    if (!peer)
        return FC_RUNTIME_ENOTFOUND;

    slot = alloc_slot(h);
    if (!slot)
        return FC_RUNTIME_ENOSPACE;

    memset(slot, 0, sizeof(*slot));
    err = fc_runtime_client_remote_malloc(&h->client, peer->peer_ip, bytes, h->ack_window, &slot->mem);
    if (err != FC_RUNTIME_OK)
        return err;

    slot->used = 1;
    slot->ptr.hi = token64;
    slot->ptr.lo = slot->mem.vaddr;
    *out_ptr = slot->ptr;
    return FC_RUNTIME_OK;
}

int vmmu_free(vmmu_handle_t *h, vmmu_ptr_t ptr)
{
    struct vmmu_slot *slot;
    int err;

    if (!h)
        return FC_RUNTIME_EINVAL;
    slot = find_slot(h, ptr);
    if (!slot)
        return FC_RUNTIME_ENOTFOUND;

    err = fc_runtime_client_remote_free(&h->client, &slot->mem);
    if (err != FC_RUNTIME_OK)
        return err;

    memset(slot, 0, sizeof(*slot));
    return FC_RUNTIME_OK;
}

int vmmu_store(vmmu_handle_t *h, vmmu_ptr_t ptr, uint32_t offset, const uint8_t *src, uint32_t len)
{
    struct vmmu_slot *slot;
    struct fc_runtime_remote_mem mem;

    if (!h || !src || len == 0)
        return FC_RUNTIME_EINVAL;
    slot = find_slot(h, ptr);
    if (!slot)
        return FC_RUNTIME_ENOTFOUND;
    if (offset > slot->mem.size || len > slot->mem.size - offset)
        return FC_RUNTIME_ERANGE;

    mem = slot->mem;
    mem.vaddr += offset;
    mem.size -= offset;
    return fc_runtime_client_remote_write(&h->client, &mem, src, len);
}

int vmmu_load(vmmu_handle_t *h, vmmu_ptr_t ptr, uint32_t offset, uint8_t *dst, uint32_t len)
{
    struct vmmu_slot *slot;
    uint32_t done = 0;

    if (!h || !dst || len == 0)
        return FC_RUNTIME_EINVAL;
    slot = find_slot(h, ptr);
    if (!slot)
        return FC_RUNTIME_ENOTFOUND;
    if (offset > slot->mem.size || len > slot->mem.size - offset)
        return FC_RUNTIME_ERANGE;

    while (done < len) {
        uint32_t n = len - done;
        int err;
        if (n > FC_RUNTIME_DATA_MAX)
            n = FC_RUNTIME_DATA_MAX;
        err = fc_runtime_client_remote_read(&h->client, &slot->mem, offset + done, n, dst + done);
        if (err != FC_RUNTIME_OK)
            return err;
        done += n;
    }

    return FC_RUNTIME_OK;
}

int vmmu_commit(vmmu_handle_t *h, vmmu_ptr_t ptr, vmmu_commit_token_t *tok)
{
    struct vmmu_slot *slot;
    uint16_t end_chunk;
    uint32_t contiguous = 0;
    int err;

    if (!h || !tok)
        return FC_RUNTIME_EINVAL;
    slot = find_slot(h, ptr);
    if (!slot)
        return FC_RUNTIME_ENOTFOUND;
    if (slot->mem.total_chunks == 0)
        return FC_RUNTIME_EINVAL;

    end_chunk = (uint16_t)(slot->mem.total_chunks - 1u);
    tok->epoch_id = h->next_epoch_id++;
    tok->reserved = 0;
    err = fc_runtime_client_remote_commit(&h->client, &slot->mem, (uint16_t)tok->epoch_id,
                                          end_chunk, &contiguous);
    return err;
}

int vmmu_wait(vmmu_handle_t *h, vmmu_ptr_t ptr, const vmmu_commit_token_t *tok, uint32_t timeout_ms)
{
    struct vmmu_slot *slot;
    uint64_t start_ms;
    struct fc_runtime_query_result qr;

    if (!h || !tok)
        return FC_RUNTIME_EINVAL;
    slot = find_slot(h, ptr);
    if (!slot)
        return FC_RUNTIME_ENOTFOUND;

    start_ms = monotonic_ms();
    for (;;) {
        uint64_t contiguous_bytes;
        int err = fc_runtime_client_remote_query(&h->client, &slot->mem, &qr);
        if (err != FC_RUNTIME_OK)
            return err;
        contiguous_bytes = (uint64_t)qr.contiguous_chunks * FC_RUNTIME_DATA_MAX;
        if (contiguous_bytes >= slot->mem.size)
            return FC_RUNTIME_OK;
        if (timeout_ms > 0 && monotonic_ms() - start_ms >= timeout_ms)
            return -ETIMEDOUT;
        usleep(1000);
    }
}
