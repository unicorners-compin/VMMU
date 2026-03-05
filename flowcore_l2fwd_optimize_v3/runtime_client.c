#include <arpa/inet.h>
#include <endian.h>
#include <stdlib.h>
#include <string.h>

#include "runtime_client.h"

#define FC_RUNTIME_RTO_MAX_RETRY 8u
#define FC_RUNTIME_RECOVERY_MAX_ROUNDS 16u
#define FC_RUNTIME_EIO_RX -1002
#define FC_RUNTIME_EIO_MISMATCH -1003
#define FC_RUNTIME_CLIENT_MAX_INFLIGHT_LIMIT 4u

static uint32_t runtime_next_req_id(struct fc_runtime_client *c)
{
    return __atomic_fetch_add(&c->req_seq, 1u, __ATOMIC_RELAXED);
}

static uint8_t runtime_parse_max_inflight_env(void)
{
    const char *v = getenv("FC_CLIENT_MAX_INFLIGHT");
    char *end = NULL;
    unsigned long n;

    if (!v || v[0] == '\0')
        return 1;
    n = strtoul(v, &end, 10);
    if (!end || *end != '\0' || n == 0)
        return 1;
    if (n > FC_RUNTIME_CLIENT_MAX_INFLIGHT_LIMIT)
        n = FC_RUNTIME_CLIENT_MAX_INFLIGHT_LIMIT;
    return (uint8_t)n;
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

static int runtime_exchange(struct fc_runtime_client *c,
                            struct fc_runtime_hdr *req_h,
                            const uint8_t *req_data,
                            struct fc_runtime_hdr *resp_h,
                            uint8_t *resp_data,
                            int expect_resp)
{
    uint8_t tx[FC_RUNTIME_PAYLOAD_LEN];
    uint8_t rx[FC_RUNTIME_PAYLOAD_LEN];
    uint16_t rx_len = 0;
    struct fc_runtime_hdr net_h;
    int err;

    if (!c || !c->exchange || !req_h)
        return FC_RUNTIME_EINVAL;

    memset(tx, 0, sizeof(tx));
    net_h = *req_h;
    hdr_hton(&net_h);
    memcpy(tx, &net_h, sizeof(net_h));
    if (req_data)
        memcpy(tx + FC_RUNTIME_HDR_LEN, req_data, FC_RUNTIME_DATA_MAX);

    err = c->exchange(tx, FC_RUNTIME_PAYLOAD_LEN,
                      rx, &rx_len,
                      expect_resp ? c->timeout_ms : 0,
                      c->arg);
    if (err != 0)
        return err;

    if (!expect_resp)
        return FC_RUNTIME_OK;

    if (rx_len != FC_RUNTIME_PAYLOAD_LEN)
        return FC_RUNTIME_EIO_RX;

    memcpy(resp_h, rx, sizeof(*resp_h));
    hdr_ntoh(resp_h);
    if (resp_h->magic != FC_RUNTIME_MAGIC || resp_h->version != FC_RUNTIME_VERSION)
        return FC_RUNTIME_EIO_MISMATCH;
    if (resp_h->req_id != req_h->req_id ||
        resp_h->opcode != req_h->opcode ||
        resp_h->session_id != req_h->session_id)
        return FC_RUNTIME_EIO_MISMATCH;
    if (resp_data && resp_h->data_len > 0 && resp_h->data_len <= FC_RUNTIME_DATA_MAX)
        memcpy(resp_data, rx + FC_RUNTIME_HDR_LEN, resp_h->data_len);

    return (int)resp_h->status;
}

static int runtime_exchange_retry(struct fc_runtime_client *c,
                                  struct fc_runtime_hdr *req_h,
                                  const uint8_t *req_data,
                                  struct fc_runtime_hdr *resp_h,
                                  uint8_t *resp_data,
                                  int expect_resp,
                                  uint32_t max_retry)
{
    uint32_t i;
    int err = FC_RUNTIME_ENOTFOUND;
    uint32_t active;
    uint32_t max_inflight;

    if (!c || !req_h)
        return FC_RUNTIME_EINVAL;
    max_inflight = c->max_inflight == 0 ? 1u : (uint32_t)c->max_inflight;
    while (1) {
        active = __atomic_load_n(&c->pending_active, __ATOMIC_ACQUIRE);
        if (active >= max_inflight) {
            c->stat_pending_busy++;
            return FC_RUNTIME_EUNSUPPORTED;
        }
        if (__atomic_compare_exchange_n(&c->pending_active, &active, active + 1u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            break;
    }
    c->pending_req_id = req_h->req_id;
    c->pending_opcode = req_h->opcode;

    for (i = 0; i <= max_retry; i++) {
        err = runtime_exchange(c, req_h, req_data, resp_h, resp_data, expect_resp);
        if (err >= 0)
            break;
        if (err == FC_RUNTIME_EIO_MISMATCH)
            c->stat_mismatch_err++;
        else if (err == FC_RUNTIME_EIO_RX)
            c->stat_rx_err++;
        if (i < max_retry)
            c->stat_retry++;
    }

    if (err < 0)
        c->stat_timeout_err++;

    c->pending_req_id = 0;
    c->pending_opcode = 0;
    __atomic_fetch_sub(&c->pending_active, 1u, __ATOMIC_ACQ_REL);
    return err;
}

static int runtime_is_idempotent_replay_ok(uint8_t opcode, int err)
{
    if (err != FC_RUNTIME_EREPLAY && err != FC_RUNTIME_ELATE_REPLAY)
        return 0;
    return opcode == FC_RUNTIME_OP_WRITE || opcode == FC_RUNTIME_OP_FREE;
}

static int send_write_chunk(struct fc_runtime_client *c,
                            const struct fc_runtime_remote_mem *mem,
                            const uint8_t *src,
                            uint32_t len,
                            uint16_t total_chunks,
                            uint16_t win,
                            uint8_t opcode,
                            uint16_t chunk_id,
                            int force_ack,
                            struct fc_runtime_hdr *resp_h,
                            uint8_t *resp_payload,
                            int *got_ack)
{
    struct fc_runtime_hdr req;
    uint8_t chunk[FC_RUNTIME_DATA_MAX];
    uint32_t off;
    uint32_t n;
    int need_ack;
    int err;

    off = (uint32_t)chunk_id * FC_RUNTIME_DATA_MAX;
    if (off >= len)
        return FC_RUNTIME_EINVAL;
    n = len - off;
    if (n > FC_RUNTIME_DATA_MAX)
        n = FC_RUNTIME_DATA_MAX;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = opcode;
    req.req_id = runtime_next_req_id(c);
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.offset = off;
    req.size = mem->size;
    req.region_id = mem->region_id;
    req.generation = mem->generation;
    req.chunk_id = chunk_id;
    req.total_chunks = total_chunks;
    req.data_len = (uint16_t)n;
    req.ack_window = win;
    if (off + n == len)
        req.flags |= FC_RUNTIME_F_EPOCH_LAST;

    need_ack = (opcode == FC_RUNTIME_OP_WRITE) &&
               (force_ack || (((chunk_id + 1u) % win) == 0u) || (off + n == len));
    if (need_ack)
        req.flags |= FC_RUNTIME_F_ACK;

    memset(chunk, 0, sizeof(chunk));
    memcpy(chunk, src + off, n);

    if (got_ack)
        *got_ack = need_ack ? 1 : 0;

    if (need_ack) {
        err = runtime_exchange_retry(c, &req, chunk, resp_h, resp_payload, 1, FC_RUNTIME_RTO_MAX_RETRY);
        if (runtime_is_idempotent_replay_ok(opcode, err))
            return FC_RUNTIME_OK;
    } else {
        err = runtime_exchange(c, &req, chunk, NULL, NULL, 0);
    }
    return err;
}

static int parse_sack_ext(const uint8_t *payload,
                          uint16_t payload_len,
                          struct fc_runtime_ack_ext *out)
{
    const struct fc_runtime_ack_ext *ext;
    uint16_t i;
    uint16_t n;

    if (!payload || !out || payload_len < 8)
        return FC_RUNTIME_EINVAL;

    ext = (const struct fc_runtime_ack_ext *)payload;
    out->type = ntohs(ext->type);
    out->nr_blocks = ntohs(ext->nr_blocks);
    out->cumulative_ack = ntohs(ext->cumulative_ack);
    out->highest_seen = ntohs(ext->highest_seen);
    if (out->type != FC_RUNTIME_ACK_EXT_TYPE_SACK)
        return FC_RUNTIME_EUNSUPPORTED;

    n = out->nr_blocks;
    if (n > FC_RUNTIME_MAX_SACK_BLOCKS)
        n = FC_RUNTIME_MAX_SACK_BLOCKS;
    if ((uint32_t)payload_len < (uint32_t)(8u + n * sizeof(struct fc_runtime_sack_block)))
        return FC_RUNTIME_EINVAL;

    for (i = 0; i < n; i++) {
        out->blocks[i].start_chunk = ntohs(ext->blocks[i].start_chunk);
        out->blocks[i].end_chunk = ntohs(ext->blocks[i].end_chunk);
    }
    out->nr_blocks = n;
    return FC_RUNTIME_OK;
}

static int sack_contains_chunk(const struct fc_runtime_ack_ext *sack, uint16_t chunk)
{
    uint16_t i;
    for (i = 0; i < sack->nr_blocks; i++) {
        if (chunk >= sack->blocks[i].start_chunk && chunk <= sack->blocks[i].end_chunk)
            return 1;
    }
    return 0;
}

static void mark_acked_by_sack(uint8_t *acked, uint16_t total_chunks, const struct fc_runtime_ack_ext *sack)
{
    uint16_t i;
    uint16_t j;
    uint16_t n;

    if (!acked || !sack)
        return;

    n = sack->cumulative_ack;
    if (n > total_chunks)
        n = total_chunks;
    for (i = 0; i < n; i++)
        acked[i] = 1;

    for (i = 0; i < sack->nr_blocks; i++) {
        uint16_t s = sack->blocks[i].start_chunk;
        uint16_t e = sack->blocks[i].end_chunk;
        if (s >= total_chunks)
            continue;
        if (e >= total_chunks)
            e = (uint16_t)(total_chunks - 1);
        for (j = s; j <= e; j++)
            acked[j] = 1;
    }
}

static int all_chunks_acked(const uint8_t *acked, uint16_t total_chunks)
{
    uint16_t i;
    if (!acked)
        return 0;
    for (i = 0; i < total_chunks; i++) {
        if (!acked[i])
            return 0;
    }
    return 1;
}

int fc_runtime_client_init(struct fc_runtime_client *c,
                           fc_runtime_exchange_fn fn,
                           void *arg,
                           uint32_t timeout_ms)
{
    if (!c || !fn)
        return FC_RUNTIME_EINVAL;
    memset(c, 0, sizeof(*c));
    c->exchange = fn;
    c->arg = arg;
    c->transport_kind = FC_RUNTIME_TRANSPORT_EXCHANGE_CB;
    c->timeout_ms = timeout_ms == 0 ? 100 : timeout_ms;
    c->req_seq = 1;
    c->session_id = 1;
    c->max_inflight = runtime_parse_max_inflight_env();
    return FC_RUNTIME_OK;
}

int fc_runtime_client_set_transport_kind(struct fc_runtime_client *c, uint8_t kind)
{
    if (!c)
        return FC_RUNTIME_EINVAL;
    c->transport_kind = kind;
    return FC_RUNTIME_OK;
}

const char *fc_runtime_client_transport_name(const struct fc_runtime_client *c)
{
    if (!c)
        return "invalid";
    switch (c->transport_kind) {
    case FC_RUNTIME_TRANSPORT_EXCHANGE_CB:
        return "exchange-callback";
    case FC_RUNTIME_TRANSPORT_DPDK:
        return "dpdk";
    default:
        return "unknown";
    }
}

int fc_runtime_client_set_session(struct fc_runtime_client *c, uint16_t session_id)
{
    if (!c || session_id == 0)
        return FC_RUNTIME_EINVAL;
    c->session_id = session_id;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_malloc(struct fc_runtime_client *c,
                                    const uint8_t peer_ip[16],
                                    uint32_t bytes,
                                    uint16_t ack_window,
                                    struct fc_runtime_remote_mem *out)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !peer_ip || !out || bytes == 0)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_REMOTE_MALLOC;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = runtime_next_req_id(c);
    req.session_id = c->session_id;
    memcpy(req.peer_ip, peer_ip, 16);
    req.size = bytes;
    req.ack_window = ack_window == 0 ? 64 : ack_window;

    err = runtime_exchange_retry(c, &req, NULL, &resp, NULL, 1, FC_RUNTIME_RTO_MAX_RETRY);
    if (err != FC_RUNTIME_OK)
        return err;

    memset(out, 0, sizeof(*out));
    memcpy(out->peer_ip, peer_ip, 16);
    out->session_id = c->session_id;
    out->vaddr = resp.vaddr;
    out->size = resp.size;
    out->region_id = resp.region_id;
    out->generation = resp.generation;
    out->total_chunks = resp.total_chunks;
    out->ack_window = resp.ack_window == 0 ? req.ack_window : resp.ack_window;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_write(struct fc_runtime_client *c,
                                   const struct fc_runtime_remote_mem *mem,
                                   const uint8_t *src,
                                   uint32_t len)
{
    struct fc_runtime_hdr resp;
    struct fc_runtime_ack_ext sack;
    uint8_t ack_payload[FC_RUNTIME_DATA_MAX];
    uint32_t off = 0;
    uint16_t chunk_id = 0;
    uint16_t total_chunks;
    uint16_t win;
    uint16_t i;
    uint16_t miss;
    uint16_t highest;
    uint16_t last_cum_ack = 0;
    uint16_t dup_ack_cnt = 0;
    uint16_t recover_round = 0;
    uint8_t *acked = NULL;
    int got_ack = 0;
    int err;

    if (!c || !mem || !src || len == 0)
        return FC_RUNTIME_EINVAL;
    if (len > mem->size)
        return FC_RUNTIME_ERANGE;

    total_chunks = (uint16_t)((len + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
    win = mem->ack_window == 0 ? 64 : mem->ack_window;
    acked = calloc((size_t)total_chunks, 1);
    if (!acked)
        return FC_RUNTIME_ENOMEM;

    while (off < len) {
        err = send_write_chunk(c, mem, src, len, total_chunks, win, FC_RUNTIME_OP_WRITE,
                               chunk_id, 0, &resp, ack_payload, &got_ack);
        if (err != FC_RUNTIME_OK) {
            free(acked);
            return err;
        }

        if (got_ack && (resp.flags & FC_RUNTIME_F_ACK) != 0 && resp.data_len > 0) {
            err = parse_sack_ext(ack_payload, resp.data_len, &sack);
            if (err == FC_RUNTIME_OK) {
                mark_acked_by_sack(acked, total_chunks, &sack);
                if (sack.cumulative_ack == last_cum_ack) {
                    if (dup_ack_cnt < 65535)
                        dup_ack_cnt++;
                } else {
                    last_cum_ack = sack.cumulative_ack;
                    dup_ack_cnt = 1;
                }

                highest = sack.highest_seen;
                if (highest >= total_chunks)
                    highest = (uint16_t)(total_chunks - 1);

                if (dup_ack_cnt >= 3 && sack.cumulative_ack <= highest) {
                    for (miss = sack.cumulative_ack; miss <= highest; miss++) {
                        if (sack_contains_chunk(&sack, miss))
                            continue;
                        c->stat_retx_fast++;
                        err = send_write_chunk(c, mem, src, len, total_chunks, win, FC_RUNTIME_OP_WRITE,
                                               miss, 1, &resp, ack_payload, &got_ack);
                        if (err != FC_RUNTIME_OK) {
                            free(acked);
                            return err;
                        }
                        if (got_ack && (resp.flags & FC_RUNTIME_F_ACK) != 0 && resp.data_len > 0) {
                            if (parse_sack_ext(ack_payload, resp.data_len, &sack) == FC_RUNTIME_OK)
                                mark_acked_by_sack(acked, total_chunks, &sack);
                        }
                    }
                    dup_ack_cnt = 0;
                }

                if ((resp.flags & FC_RUNTIME_F_COMPLETE) != 0) {
                    free(acked);
                    return FC_RUNTIME_OK;
                }
            }
        }

        off += FC_RUNTIME_DATA_MAX;
        if (off > len)
            off = len;
        chunk_id++;
    }

    while (!all_chunks_acked(acked, total_chunks) && recover_round < FC_RUNTIME_RECOVERY_MAX_ROUNDS) {
        recover_round++;
        c->stat_recover_round++;
        for (i = 0; i < total_chunks; i++) {
            if (acked[i])
                continue;
            c->stat_retx_recover++;
            err = send_write_chunk(c, mem, src, len, total_chunks, win, FC_RUNTIME_OP_WRITE,
                                   i, 1, &resp, ack_payload, &got_ack);
            if (err != FC_RUNTIME_OK) {
                free(acked);
                return err;
            }
            if (got_ack && (resp.flags & FC_RUNTIME_F_ACK) != 0 && resp.data_len > 0) {
                if (parse_sack_ext(ack_payload, resp.data_len, &sack) == FC_RUNTIME_OK)
                    mark_acked_by_sack(acked, total_chunks, &sack);
            }
            if ((resp.flags & FC_RUNTIME_F_COMPLETE) != 0) {
                free(acked);
                return FC_RUNTIME_OK;
            }
        }
    }

    err = all_chunks_acked(acked, total_chunks) ? FC_RUNTIME_OK : FC_RUNTIME_ENOTFOUND;
    free(acked);
    return err;
}

int fc_runtime_client_remote_write_unreliable(struct fc_runtime_client *c,
                                              const struct fc_runtime_remote_mem *mem,
                                              const uint8_t *src,
                                              uint32_t len)
{
    uint16_t total_chunks;
    uint16_t win;
    uint16_t chunk_id = 0;
    uint32_t off = 0;
    int err;

    if (!c || !mem || !src || len == 0)
        return FC_RUNTIME_EINVAL;
    if (len > mem->size)
        return FC_RUNTIME_ERANGE;

    total_chunks = (uint16_t)((len + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
    win = mem->ack_window == 0 ? 64 : mem->ack_window;

    while (off < len) {
        err = send_write_chunk(c, mem, src, len, total_chunks, win, FC_RUNTIME_OP_WRITE_UNRELIABLE,
                               chunk_id, 0, NULL, NULL, NULL);
        if (err != FC_RUNTIME_OK)
            return err;
        off += FC_RUNTIME_DATA_MAX;
        if (off > len)
            off = len;
        chunk_id++;
    }
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_write_chunk_unreliable(struct fc_runtime_client *c,
                                                    const struct fc_runtime_remote_mem *mem,
                                                    const uint8_t *src,
                                                    uint32_t len,
                                                    uint16_t chunk_id)
{
    uint16_t total_chunks;
    uint16_t win;
    int err;

    if (!c || !mem || !src || len == 0)
        return FC_RUNTIME_EINVAL;
    if (len > mem->size)
        return FC_RUNTIME_ERANGE;

    total_chunks = (uint16_t)((len + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
    if (chunk_id >= total_chunks)
        return FC_RUNTIME_EINVAL;
    win = mem->ack_window == 0 ? 64 : mem->ack_window;

    err = send_write_chunk(c, mem, src, len, total_chunks, win, FC_RUNTIME_OP_WRITE_UNRELIABLE,
                           chunk_id, 0, NULL, NULL, NULL);
    return err;
}

int fc_runtime_client_remote_read(struct fc_runtime_client *c,
                                  const struct fc_runtime_remote_mem *mem,
                                  uint32_t offset,
                                  uint32_t len,
                                  uint8_t *out)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem || !out || len == 0 || len > FC_RUNTIME_DATA_MAX)
        return FC_RUNTIME_EINVAL;
    if (offset > mem->size || len > mem->size - offset)
        return FC_RUNTIME_ERANGE;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_READ;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = runtime_next_req_id(c);
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.offset = offset;
    req.size = len;
    req.region_id = mem->region_id;
    req.generation = mem->generation;

    err = runtime_exchange_retry(c, &req, NULL, &resp, out, 1, FC_RUNTIME_RTO_MAX_RETRY);
    if (err != FC_RUNTIME_OK)
        return err;
    if (resp.data_len != len)
        return FC_RUNTIME_ERANGE;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_free(struct fc_runtime_client *c,
                                  const struct fc_runtime_remote_mem *mem)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_FREE;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = runtime_next_req_id(c);
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.size = mem->size;
    req.region_id = mem->region_id;
    req.generation = mem->generation;

    err = runtime_exchange_retry(c, &req, NULL, &resp, NULL, 1, FC_RUNTIME_RTO_MAX_RETRY);
    if (runtime_is_idempotent_replay_ok(FC_RUNTIME_OP_FREE, err))
        return FC_RUNTIME_OK;
    if (err != FC_RUNTIME_OK)
        return err;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_commit(struct fc_runtime_client *c,
                                    const struct fc_runtime_remote_mem *mem,
                                    uint16_t epoch_id,
                                    uint16_t end_chunk,
                                    uint32_t *contiguous_chunks)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_COMMIT;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = runtime_next_req_id(c);
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.size = mem->size;
    req.region_id = mem->region_id;
    req.generation = mem->generation;
    req.chunk_id = end_chunk;
    req.ack_window = epoch_id;

    err = runtime_exchange_retry(c, &req, NULL, &resp, NULL, 1, FC_RUNTIME_RTO_MAX_RETRY);
    if (err != FC_RUNTIME_OK)
        return err;
    if (contiguous_chunks)
        *contiguous_chunks = resp.offset;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_query(struct fc_runtime_client *c,
                                   const struct fc_runtime_remote_mem *mem,
                                   struct fc_runtime_query_result *out)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem || !out)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_QUERY;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = runtime_next_req_id(c);
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.size = mem->size;
    req.region_id = mem->region_id;
    req.generation = mem->generation;

    err = runtime_exchange_retry(c, &req, NULL, &resp, NULL, 1, FC_RUNTIME_RTO_MAX_RETRY);
    if (err != FC_RUNTIME_OK)
        return err;

    memset(out, 0, sizeof(*out));
    out->contiguous_chunks = resp.offset;
    out->received_chunks = resp.ack_window;
    out->region_size = resp.size;
    out->total_chunks = resp.total_chunks;
    out->highest_seen_chunk = resp.chunk_id;
    out->epoch_id_echo = 0;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_write(struct fc_runtime_client *c,
                            const struct fc_runtime_remote_mem *mem,
                            const uint8_t *src,
                            uint32_t len)
{
    return fc_runtime_client_remote_write(c, mem, src, len);
}

int fc_runtime_client_read(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem,
                           uint32_t offset,
                           uint32_t len,
                           uint8_t *out)
{
    return fc_runtime_client_remote_read(c, mem, offset, len, out);
}

int fc_runtime_client_free(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem)
{
    return fc_runtime_client_remote_free(c, mem);
}

void fc_runtime_client_get_stats(const struct fc_runtime_client *c,
                                 struct fc_runtime_client_stats *out)
{
    if (!c || !out)
        return;
    memset(out, 0, sizeof(*out));
    out->retry = c->stat_retry;
    out->timeout_err = c->stat_timeout_err;
    out->retx_fast = c->stat_retx_fast;
    out->retx_recover = c->stat_retx_recover;
    out->recover_round = c->stat_recover_round;
    out->mismatch_err = c->stat_mismatch_err;
    out->rx_err = c->stat_rx_err;
    out->pending_busy = c->stat_pending_busy;
}
