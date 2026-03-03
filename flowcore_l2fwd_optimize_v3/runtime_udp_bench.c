#define _GNU_SOURCE
#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <rte_memcpy.h>

#include "runtime.h"
#include "runtime_ctrl_tcp.h"
#include "runtime_client.h"

#define FC_UDP_PENDING_MAX 1024
#define FC_BITMAP_BLOCK_BITS (FC_RUNTIME_DATA_MAX * 8u)
#define FC_PULL_VERIFY_MAX_DEFAULT 2

struct udp_pending_pkt {
    uint8_t payload[FC_RUNTIME_PAYLOAD_LEN];
    uint16_t len;
    struct fc_runtime_hdr hdr;
};

struct udp_exchange_ctx {
    int fd;
    uint32_t timeout_ms;
    uint64_t tx_pkts;
    uint64_t tx_bytes;
    uint64_t rx_pkts;
    uint64_t rx_bytes;
    struct udp_pending_pkt pending[FC_UDP_PENDING_MAX];
    uint16_t pending_num;
};

static int g_udp_debug = 0;

struct ctrl_tcp_client {
    int fd;
    uint32_t timeout_ms;
    uint32_t next_req_id;
};

static int ctrl_tcp_connect(struct ctrl_tcp_client *c, const char *peer_ip, int port, uint32_t timeout_ms)
{
    struct sockaddr_in sa;
    int fd;
    if (!c)
        return -1;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, peer_ip, &sa.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    c->fd = fd;
    c->timeout_ms = timeout_ms;
    c->next_req_id = 0x80000000u;
    return 0;
}

static void ctrl_tcp_close(struct ctrl_tcp_client *c)
{
    if (c && c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
}

static int ctrl_tcp_roundtrip(struct ctrl_tcp_client *c, uint16_t op,
                              const struct fc_runtime_remote_mem *mem,
                              uint16_t end_chunk,
                              uint32_t epoch_id,
                              struct fc_ctrl_tcp_resp *resp_out)
{
    struct fc_ctrl_tcp_req req;
    struct fc_ctrl_tcp_resp resp;
    struct pollfd pfd;
    if (!c || c->fd < 0 || !mem)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_CTRL_TCP_MAGIC;
    req.version = FC_CTRL_TCP_VERSION;
    req.op = op;
    req.session_id = mem->session_id;
    req.generation = mem->generation;
    req.epoch_id = epoch_id;
    req.req_id = c->next_req_id++;
    req.region_id = mem->region_id;
    req.region_size = mem->size;
    req.vaddr = mem->vaddr;
    req.end_chunk = end_chunk;
    req.total_chunks = mem->total_chunks;
    rte_memcpy(req.peer_ip, mem->peer_ip, sizeof(req.peer_ip));
    if (send(c->fd, &req, sizeof(req), 0) != (ssize_t)sizeof(req))
        return FC_RUNTIME_ERANGE;

    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = c->fd;
    pfd.events = POLLIN;
    if (poll(&pfd, 1, (int)c->timeout_ms) <= 0)
        return FC_RUNTIME_ERANGE;
    if (recv(c->fd, &resp, sizeof(resp), MSG_WAITALL) != (ssize_t)sizeof(resp))
        return FC_RUNTIME_ERANGE;
    if (resp.magic != FC_CTRL_TCP_MAGIC || resp.version != FC_CTRL_TCP_VERSION || resp.op != op)
        return FC_RUNTIME_EINVAL;
    if (resp_out)
        *resp_out = resp;
    if (resp.status != 0) {
        return (int)resp.status;
    }
    return FC_RUNTIME_OK;
}

struct pull_dual_shared {
    struct fc_runtime_client *tx_client;
    struct fc_runtime_client *ctrl_client;
    struct fc_runtime_remote_mem mem;
    struct fc_runtime_remote_mem data_mem;
    const uint8_t *src;
    uint32_t payload_bytes;
    uint16_t data_chunks;
    uint32_t bitmap_blocks;
    uint32_t bitmap_base;
    uint16_t pull_verify_max;
    atomic_uint tx_sent_chunks;
    atomic_uint req_seq;
    atomic_int tx_done;
    atomic_int tx_err;
    atomic_int ctrl_err;
};

struct commit_dual_shared {
    struct fc_runtime_client *ctrl_client;
    struct fc_runtime_remote_mem mem;
    uint32_t payload_bytes;
    uint16_t total_chunks;
    uint32_t commit_interval;
    uint32_t query_interval;
    uint64_t epoch_bytes;
    atomic_uint produced_rounds;
    atomic_int tx_done;
    atomic_int ctrl_err;
    atomic_uint req_seq;
    uint64_t commit_soft_fail;
    uint64_t retry_commit;
    uint64_t retry_query;
};

static int bit_is_set(const uint8_t *bm, uint32_t bit)
{
    return (bm[bit / 8u] & (uint8_t)(1u << (bit % 8u))) != 0;
}

static int resend_missing_ranges(struct fc_runtime_client *c,
                                 const struct fc_runtime_remote_mem *mem,
                                 const uint8_t *src,
                                 uint32_t len,
                                 const uint8_t *bm,
                                 uint32_t c0,
                                 uint32_t c1,
                                 atomic_uint *req_seq_shared)
{
    uint32_t cidx = c0;
    int err = FC_RUNTIME_OK;
    while (cidx < c1) {
        uint32_t local = cidx - c0;
        uint32_t miss_start;
        uint32_t miss_end;

        if (bit_is_set(bm, local)) {
            cidx++;
            continue;
        }

        miss_start = cidx;
        miss_end = cidx + 1;
        while (miss_end < c1) {
            uint32_t local_end = miss_end - c0;
            if (bit_is_set(bm, local_end))
                break;
            miss_end++;
        }

        for (cidx = miss_start; cidx < miss_end; cidx++) {
            if (req_seq_shared)
                c->req_seq = atomic_fetch_add_explicit(req_seq_shared, 1u, memory_order_relaxed);
            err = fc_runtime_client_remote_write_chunk_unreliable(c, mem, src, len, (uint16_t)cidx);
            if (err != FC_RUNTIME_OK)
                return err;
        }
    }
    return FC_RUNTIME_OK;
}

static int resend_missing_ctrl_ranges(struct fc_runtime_client *c,
                                      const struct fc_runtime_remote_mem *mem,
                                      const uint8_t *src,
                                      uint32_t len,
                                      const struct fc_ctrl_tcp_resp *resp,
                                      uint64_t *repair_chunks)
{
    uint16_t bi;
    if (!c || !mem || !src || !resp)
        return FC_RUNTIME_EINVAL;
    for (bi = 0; bi < resp->missing_nr && bi < 16u; bi++) {
        uint16_t s = resp->missing[bi].start_chunk;
        uint16_t e = resp->missing[bi].end_chunk;
        if (e < s)
            continue;
        for (uint16_t cidx = s; cidx <= e; cidx++) {
            int err = fc_runtime_client_remote_write_chunk_unreliable(c, mem, src, len, cidx);
            if (err != FC_RUNTIME_OK)
                return err;
            if (repair_chunks)
                (*repair_chunks)++;
        }
    }
    return FC_RUNTIME_OK;
}

static void pin_thread_if_needed(const char *env_name)
{
    const char *core_env = getenv(env_name);
    cpu_set_t cpuset;
    int core_id;
    if (!core_env || core_env[0] == '\0')
        return;
    core_id = atoi(core_env);
    if (core_id < 0)
        return;
    CPU_ZERO(&cpuset);
    CPU_SET((unsigned)core_id, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset);
}

static void *pull_tx_thread_main(void *arg)
{
    struct pull_dual_shared *s = (struct pull_dual_shared *)arg;
    uint16_t cidx;
    int err = FC_RUNTIME_OK;
    pin_thread_if_needed("FC_TX_CORE");
    for (cidx = 0; cidx < s->data_chunks; cidx++) {
        s->tx_client->req_seq = atomic_fetch_add_explicit(&s->req_seq, 1u, memory_order_relaxed);
        err = fc_runtime_client_remote_write_chunk_unreliable(s->tx_client, &s->data_mem, s->src,
                                                              s->payload_bytes, cidx);
        if (err != FC_RUNTIME_OK)
            break;
        atomic_store_explicit(&s->tx_sent_chunks, (unsigned)cidx + 1u, memory_order_release);
    }
    atomic_store_explicit(&s->tx_done, 1, memory_order_release);
    atomic_store_explicit(&s->tx_err, err, memory_order_release);
    return NULL;
}

static void *pull_ctrl_thread_main(void *arg)
{
    struct pull_dual_shared *s = (struct pull_dual_shared *)arg;
    uint8_t bm[FC_RUNTIME_DATA_MAX];
    uint32_t blk;
    int err = FC_RUNTIME_OK;
    int last_read_err = FC_RUNTIME_OK;
    pin_thread_if_needed("FC_CTRL_CORE");

    for (blk = 0; blk < s->bitmap_blocks; blk++) {
        uint32_t c0 = blk * FC_BITMAP_BLOCK_BITS;
        uint32_t c1 = c0 + FC_BITMAP_BLOCK_BITS;
        uint8_t blk_done = 0;
        uint16_t rr;

        if (c1 > s->data_chunks)
            c1 = s->data_chunks;

        while (atomic_load_explicit(&s->tx_sent_chunks, memory_order_acquire) < c1) {
            if (atomic_load_explicit(&s->tx_done, memory_order_acquire) &&
                atomic_load_explicit(&s->tx_sent_chunks, memory_order_acquire) < c1) {
                err = FC_RUNTIME_EINVAL;
                atomic_store_explicit(&s->ctrl_err, err, memory_order_release);
                return NULL;
            }
            usleep(20);
        }

        for (rr = 0; rr < s->pull_verify_max && !blk_done; rr++) {
            s->ctrl_client->req_seq = atomic_fetch_add_explicit(&s->req_seq, 1u, memory_order_relaxed);
            err = fc_runtime_client_remote_read(s->ctrl_client, &s->mem,
                                                s->bitmap_base + blk * FC_RUNTIME_DATA_MAX,
                                                FC_RUNTIME_DATA_MAX, bm);
            if (err != FC_RUNTIME_OK) {
                last_read_err = err;
                usleep(200);
                continue;
            }

            blk_done = 1;
            for (uint32_t cidx = c0; cidx < c1; cidx++) {
                if (!bit_is_set(bm, cidx - c0)) {
                    blk_done = 0;
                    break;
                }
            }
            if (!blk_done) {
                err = resend_missing_ranges(s->ctrl_client, &s->data_mem, s->src, s->payload_bytes,
                                            bm, c0, c1, &s->req_seq);
                if (err != FC_RUNTIME_OK) {
                    atomic_store_explicit(&s->ctrl_err, err, memory_order_release);
                    return NULL;
                }
                usleep(200);
            }
        }

        if (!blk_done) {
            atomic_store_explicit(&s->ctrl_err,
                                  last_read_err == FC_RUNTIME_OK ? FC_RUNTIME_ERANGE : last_read_err,
                                  memory_order_release);
            return NULL;
        }
    }

    atomic_store_explicit(&s->ctrl_err, FC_RUNTIME_OK, memory_order_release);
    return NULL;
}

static void *commit_ctrl_thread_main(void *arg)
{
    struct commit_dual_shared *s = (struct commit_dual_shared *)arg;
    uint32_t next_round = 0;
    int err = FC_RUNTIME_OK;
    uint32_t contiguous = 0;
    struct fc_runtime_query_result qr;
    pin_thread_if_needed("FC_CTRL_CORE");

    while (1) {
        uint32_t produced = atomic_load_explicit(&s->produced_rounds, memory_order_acquire);
        if (next_round >= produced) {
            if (atomic_load_explicit(&s->tx_done, memory_order_acquire))
                break;
            usleep(50);
            continue;
        }

        if ((s->epoch_bytes > 0 &&
             (((uint64_t)(next_round + 1) * (uint64_t)s->payload_bytes) % s->epoch_bytes) == 0) ||
            (s->epoch_bytes == 0 && (next_round % s->commit_interval) == 0)) {
            uint64_t retry_before = s->ctrl_client->stat_retry;
            s->ctrl_client->req_seq = atomic_fetch_add_explicit(&s->req_seq, 1u, memory_order_relaxed);
            err = fc_runtime_client_remote_commit(s->ctrl_client, &s->mem, (uint16_t)(next_round & 0xffffu),
                                                  (uint16_t)(s->total_chunks == 0 ? 0 : (s->total_chunks - 1)),
                                                  &contiguous);
            s->retry_commit += (s->ctrl_client->stat_retry - retry_before);
            if (err == FC_RUNTIME_ERANGE || err == FC_RUNTIME_ENOTFOUND || err == FC_RUNTIME_EREPLAY) {
                s->commit_soft_fail++;
                err = FC_RUNTIME_OK;
            }
            if (err != FC_RUNTIME_OK)
                break;
        }

        if ((next_round % s->query_interval) == 0) {
            uint64_t retry_before = s->ctrl_client->stat_retry;
            s->ctrl_client->req_seq = atomic_fetch_add_explicit(&s->req_seq, 1u, memory_order_relaxed);
            err = fc_runtime_client_remote_query(s->ctrl_client, &s->mem, &qr);
            s->retry_query += (s->ctrl_client->stat_retry - retry_before);
            if (err == FC_RUNTIME_ERANGE || err == FC_RUNTIME_ENOTFOUND || err == FC_RUNTIME_EREPLAY) {
                s->commit_soft_fail++;
                err = FC_RUNTIME_OK;
            }
            if (err != FC_RUNTIME_OK)
                break;
        }
        next_round++;
    }

    atomic_store_explicit(&s->ctrl_err, err, memory_order_release);
    return NULL;
}

static int create_udp_socket(const char *peer_ip_str, int port)
{
    int fd;
    struct sockaddr_in peer;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    {
        int sz = 16 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    }
    memset(&peer, 0, sizeof(peer));
    peer.sin_family = AF_INET;
    peer.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, peer_ip_str, &peer.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int verify_remote_payload(struct fc_runtime_client *c,
                                 const struct fc_runtime_remote_mem *mem,
                                 const uint8_t *expected,
                                 uint32_t len)
{
    uint8_t tmp[FC_RUNTIME_DATA_MAX];
    uint32_t off = 0;
    int err;
    while (off < len) {
        uint32_t n = len - off;
        if (n > FC_RUNTIME_DATA_MAX)
            n = FC_RUNTIME_DATA_MAX;
        err = fc_runtime_client_remote_read(c, mem, off, n, tmp);
        if (err != FC_RUNTIME_OK)
            return err;
        if (memcmp(tmp, expected + off, n) != 0)
            return FC_RUNTIME_ERANGE;
        off += n;
    }
    return FC_RUNTIME_OK;
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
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

static int hdr_match_req(const struct fc_runtime_hdr *req, const struct fc_runtime_hdr *resp)
{
    if (!req || !resp)
        return 0;
    return req->req_id == resp->req_id &&
           req->opcode == resp->opcode &&
           req->session_id == resp->session_id;
}

static int pending_pop_match(struct udp_exchange_ctx *ctx,
                             const struct fc_runtime_hdr *req,
                             uint8_t *rx_payload,
                             uint16_t *rx_len)
{
    uint16_t i;
    if (!ctx || !req || !rx_payload || !rx_len)
        return 0;
    for (i = 0; i < ctx->pending_num; i++) {
        if (hdr_match_req(req, &ctx->pending[i].hdr)) {
            memcpy(rx_payload, ctx->pending[i].payload, ctx->pending[i].len);
            *rx_len = ctx->pending[i].len;
            if (i + 1 < ctx->pending_num)
                memmove(&ctx->pending[i], &ctx->pending[i + 1],
                        (size_t)(ctx->pending_num - i - 1) * sizeof(ctx->pending[0]));
            ctx->pending_num--;
            return 1;
        }
    }
    return 0;
}

static void pending_push(struct udp_exchange_ctx *ctx, const uint8_t *payload, uint16_t len)
{
    struct fc_runtime_hdr h;
    if (!ctx || !payload || len != FC_RUNTIME_PAYLOAD_LEN)
        return;
    memcpy(&h, payload, sizeof(h));
    hdr_ntoh(&h);
    if (h.magic != FC_RUNTIME_MAGIC || h.version != FC_RUNTIME_VERSION)
        return;
    if (ctx->pending_num >= FC_UDP_PENDING_MAX) {
        memmove(&ctx->pending[0], &ctx->pending[1], (FC_UDP_PENDING_MAX - 1) * sizeof(ctx->pending[0]));
        ctx->pending_num = FC_UDP_PENDING_MAX - 1;
    }
    memcpy(ctx->pending[ctx->pending_num].payload, payload, len);
    ctx->pending[ctx->pending_num].len = len;
    ctx->pending[ctx->pending_num].hdr = h;
    ctx->pending_num++;
}

static int udp_exchange(const uint8_t *tx_payload,
                        uint16_t tx_len,
                        uint8_t *rx_payload,
                        uint16_t *rx_len,
                        uint32_t timeout_ms,
                        void *arg)
{
    struct udp_exchange_ctx *ctx = (struct udp_exchange_ctx *)arg;
    struct pollfd pfd;
    struct fc_runtime_hdr req_h;
    ssize_t n;
    double deadline;

    if (!ctx || !tx_payload || tx_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;

    memcpy(&req_h, tx_payload, sizeof(req_h));
    hdr_ntoh(&req_h);
    if (req_h.magic != FC_RUNTIME_MAGIC || req_h.version != FC_RUNTIME_VERSION)
        return -1;

    if (rx_payload && rx_len) {
        if (pending_pop_match(ctx, &req_h, rx_payload, rx_len))
            return 0;
    }

    n = send(ctx->fd, tx_payload, tx_len, 0);
    if (n != tx_len)
        return -1;
    ctx->tx_pkts++;
    ctx->tx_bytes += (uint64_t)n;

    if (!rx_payload || !rx_len) {
        return 0;
    }
    if (timeout_ms == 0) {
        *rx_len = 0;
        return 0;
    }

    deadline = now_sec() + (double)(timeout_ms ? timeout_ms : ctx->timeout_ms) / 1000.0;
    pfd.fd = ctx->fd;
    pfd.events = POLLIN;
    for (;;) {
        int to_ms;
        struct fc_runtime_hdr resp_h;
        double now = now_sec();
        if (now >= deadline) {
            if (g_udp_debug) {
                fprintf(stderr, "timeout req_id=%u op=%u session=%u pending=%u\n",
                        req_h.req_id, req_h.opcode, req_h.session_id, ctx->pending_num);
            }
            return -2;
        }
        to_ms = (int)((deadline - now) * 1000.0);
        if (to_ms < 1)
            to_ms = 1;
        if (poll(&pfd, 1, to_ms) <= 0) {
            if (g_udp_debug) {
                fprintf(stderr, "poll-timeout req_id=%u op=%u session=%u pending=%u\n",
                        req_h.req_id, req_h.opcode, req_h.session_id, ctx->pending_num);
            }
            return -2;
        }
        n = recv(ctx->fd, rx_payload, FC_RUNTIME_PAYLOAD_LEN, 0);
        if (n <= 0)
            continue;
        ctx->rx_pkts++;
        ctx->rx_bytes += (uint64_t)n;
        if (n != FC_RUNTIME_PAYLOAD_LEN) {
            continue;
        }
        memcpy(&resp_h, rx_payload, sizeof(resp_h));
        hdr_ntoh(&resp_h);
        if (resp_h.magic != FC_RUNTIME_MAGIC || resp_h.version != FC_RUNTIME_VERSION)
            continue;
        if (hdr_match_req(&req_h, &resp_h)) {
            *rx_len = (uint16_t)n;
            return 0;
        }
        if (g_udp_debug) {
            fprintf(stderr, "mismatch resp req_id=%u op=%u sid=%u expect req_id=%u op=%u sid=%u\n",
                    resp_h.req_id, resp_h.opcode, resp_h.session_id,
                    req_h.req_id, req_h.opcode, req_h.session_id);
        }
        pending_push(ctx, rx_payload, (uint16_t)n);
    }
}

int main(int argc, char **argv)
{
    const char *peer_ip_str = "172.17.0.12";
    int port = 39090;
    uint32_t payload_bytes = 16u * 1024u * 1024u;
    int rounds = 20;
    uint16_t ack_window = 64;
    int duration_sec = 0;
    int unreliable = 0;
    int pull_reliable = 0;
    int pull_dual = 0;
    int async_bitmap = 0;
    int commit_dual = 0;
    int single_alloc = 1;
    int commit_query = 0;
    int strict_verify = 0;
    int ctrl_tcp = 0;
    int ctrl_repair = 0;
    uint32_t ctrl_repair_max_rounds = 1;
    int ctrl_tcp_port = 39091;
    uint32_t commit_interval = 1;
    uint32_t query_interval = 16;
    uint64_t epoch_bytes = 0;
    uint16_t pull_verify_max = FC_PULL_VERIFY_MAX_DEFAULT;
    int fd;
    struct sockaddr_in peer;
    struct udp_exchange_ctx xctx;
    struct fc_runtime_client c;
    struct fc_runtime_client c2;
    int fd2 = -1;
    struct fc_runtime_remote_mem m;
    uint8_t *src = NULL;
    uint8_t peer_ip6[16] = {0};
    int err;
    int i;
    double begin;
    double end;
    double dur;
    uint64_t total_payload = 0;
    uint64_t total_payload_pkts = 0;
    struct fc_runtime_client_stats st;
    uint64_t retx_total;
    uint16_t client_sid = 0;
    uint64_t commit_soft_fail = 0;
    uint64_t retry_write = 0;
    uint64_t retry_commit = 0;
    uint64_t retry_query = 0;
    uint64_t repair_chunks = 0;
    uint64_t repair_rounds = 0;
    uint64_t repair_fail_rounds = 0;
    uint64_t bytes_since_commit = 0;
    struct ctrl_tcp_client ctrlc;
    memset(&ctrlc, 0, sizeof(ctrlc));
    ctrlc.fd = -1;
    if (getenv("FC_UDP_BENCH_DEBUG"))
        g_udp_debug = 1;
    if (getenv("FC_UNRELIABLE_WRITE"))
        unreliable = 1;
    if (getenv("FC_PULL_RELIABLE"))
        pull_reliable = 1;
    if (getenv("FC_PULL_DUAL"))
        pull_dual = 1;
    if (getenv("FC_ASYNC_BITMAP"))
        async_bitmap = 1;
    if (getenv("FC_COMMIT_DUAL"))
        commit_dual = 1;
    if (getenv("FC_SINGLE_ALLOC"))
        single_alloc = 1;
    if (getenv("FC_PER_ROUND_ALLOC"))
        single_alloc = 0;
    if (getenv("FC_COMMIT_QUERY"))
        commit_query = 1;
    if (getenv("FC_STRICT_VERIFY"))
        strict_verify = 1;
    if (getenv("FC_CTRL_TCP"))
        ctrl_tcp = 1;
    if (getenv("FC_CTRL_REPAIR"))
        ctrl_repair = 1;
    if (getenv("FC_CTRL_REPAIR_MAX_ROUNDS")) {
        long v = strtol(getenv("FC_CTRL_REPAIR_MAX_ROUNDS"), NULL, 10);
        if (v >= 1 && v <= 64)
            ctrl_repair_max_rounds = (uint32_t)v;
    }
    if (getenv("FC_CTRL_TCP_PORT")) {
        long v = strtol(getenv("FC_CTRL_TCP_PORT"), NULL, 10);
        if (v > 0 && v < 65536)
            ctrl_tcp_port = (int)v;
    }
    if (getenv("FC_COMMIT_INTERVAL")) {
        long v = strtol(getenv("FC_COMMIT_INTERVAL"), NULL, 10);
        if (v >= 1 && v <= 1000000)
            commit_interval = (uint32_t)v;
    }
    if (getenv("FC_QUERY_INTERVAL")) {
        long v = strtol(getenv("FC_QUERY_INTERVAL"), NULL, 10);
        if (v >= 1 && v <= 1000000)
            query_interval = (uint32_t)v;
    }
    if (getenv("FC_EPOCH_BYTES")) {
        unsigned long long v = strtoull(getenv("FC_EPOCH_BYTES"), NULL, 10);
        if (v >= FC_RUNTIME_DATA_MAX && v <= (1ull << 34))
            epoch_bytes = (uint64_t)v;
    }
    if (getenv("FC_PULL_VERIFY_MAX")) {
        long v = strtol(getenv("FC_PULL_VERIFY_MAX"), NULL, 10);
        if (v >= 1 && v <= 4096)
            pull_verify_max = (uint16_t)v;
    }

    if (argc > 1)
        peer_ip_str = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);
    if (argc > 3)
        payload_bytes = (uint32_t)strtoul(argv[3], NULL, 10);
    if (argc > 4)
        rounds = atoi(argv[4]);
    if (argc > 5)
        ack_window = (uint16_t)atoi(argv[5]);
    if (argc > 6)
        duration_sec = atoi(argv[6]);

    if (payload_bytes == 0 || ack_window == 0 || (rounds <= 0 && duration_sec <= 0)) {
        printf("usage: %s [peer_ip] [port] [payload_bytes] [rounds] [ack_window] [duration_sec]\n", argv[0]);
        return 1;
    }
    if (commit_dual && !commit_query) {
        printf("FAIL: FC_COMMIT_DUAL requires FC_COMMIT_QUERY=1\n");
        return 1;
    }
    if (commit_dual && !single_alloc) {
        printf("FAIL: FC_COMMIT_DUAL requires FC_SINGLE_ALLOC=1\n");
        return 1;
    }
    if (ctrl_tcp && !commit_query) {
        printf("FAIL: FC_CTRL_TCP requires FC_COMMIT_QUERY=1\n");
        return 1;
    }

    fd = create_udp_socket(peer_ip_str, port);
    if (fd < 0) {
        perror("socket/connect");
        return 2;
    }
    if (pull_dual || commit_dual) {
        fd2 = create_udp_socket(peer_ip_str, port);
        if (fd2 < 0) {
            perror("socket/connect(fd2)");
            close(fd);
            return 2;
        }
    }

    memset(&peer, 0, sizeof(peer));
    peer.sin_family = AF_INET;
    peer.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, peer_ip_str, &peer.sin_addr) != 1) {
        printf("FAIL: invalid peer ip: %s\n", peer_ip_str);
        if (fd2 >= 0)
            close(fd2);
        close(fd);
        return 3;
    }

    memset(&xctx, 0, sizeof(xctx));
    xctx.fd = fd;
    xctx.timeout_ms = 1000;

    err = fc_runtime_client_init(&c, udp_exchange, &xctx, 1000);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: client init %d\n", err);
        if (fd2 >= 0)
            close(fd2);
        close(fd);
        return 5;
    }
    {
        uint16_t sid = (uint16_t)(((uint32_t)getpid() ^ (uint32_t)time(NULL)) & 0xffffu);
        if (sid == 0)
            sid = 1;
        client_sid = sid;
        fc_runtime_client_set_session(&c, sid);
    }
    if (ctrl_tcp) {
        if (ctrl_tcp_connect(&ctrlc, peer_ip_str, ctrl_tcp_port, 1000) != 0) {
            printf("FAIL: ctrl tcp connect %s:%d\n", peer_ip_str, ctrl_tcp_port);
            if (fd2 >= 0)
                close(fd2);
            close(fd);
            return 5;
        }
    }
    if (pull_dual || commit_dual) {
        struct udp_exchange_ctx *x2 = calloc(1, sizeof(*x2));
        if (!x2) {
            if (fd2 >= 0)
                close(fd2);
            close(fd);
            return 5;
        }
        x2->fd = fd2;
        x2->timeout_ms = 1000;
        err = fc_runtime_client_init(&c2, udp_exchange, x2, 1000);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: client2 init %d\n", err);
            free(x2);
            if (fd2 >= 0)
                close(fd2);
            close(fd);
            return 5;
        }
        fc_runtime_client_set_session(&c2, client_sid);
    }

    src = (uint8_t *)malloc(payload_bytes);
    if (!src) {
        printf("FAIL: malloc src\n");
        close(fd);
        return 6;
    }
    for (i = 0; i < (int)payload_bytes; i++)
        src[i] = (uint8_t)(i & 0xff);

    peer_ip6[0] = 0xfc;
    peer_ip6[15] = 0x0b;
    if (single_alloc) {
        uint32_t alloc_bytes = payload_bytes;
        if (pull_reliable) {
            uint16_t data_chunks = (uint16_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
            uint32_t bitmap_blocks = (uint32_t)((data_chunks + FC_BITMAP_BLOCK_BITS - 1) / FC_BITMAP_BLOCK_BITS);
            alloc_bytes = (uint32_t)(((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX) * FC_RUNTIME_DATA_MAX
                                     + bitmap_blocks * FC_RUNTIME_DATA_MAX);
        }
        err = fc_runtime_client_remote_malloc(&c, peer_ip6, alloc_bytes, ack_window, &m);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: remote malloc once err=%d\n", err);
            free(src);
            close(fd);
            return 7;
        }
    }

    begin = now_sec();
    if (commit_query && commit_dual) {
        struct commit_dual_shared cq;
        pthread_t ctrl_thread;
        memset(&cq, 0, sizeof(cq));
        cq.ctrl_client = &c2;
        cq.mem = m;
        cq.payload_bytes = payload_bytes;
        cq.total_chunks = (uint16_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
        cq.commit_interval = commit_interval;
        cq.query_interval = query_interval;
        cq.epoch_bytes = epoch_bytes;
        atomic_init(&cq.produced_rounds, 0);
        atomic_init(&cq.tx_done, 0);
        atomic_init(&cq.ctrl_err, FC_RUNTIME_OK);
        atomic_init(&cq.req_seq, c.req_seq);
        if (pthread_create(&ctrl_thread, NULL, commit_ctrl_thread_main, &cq) != 0) {
            printf("FAIL: commit ctrl thread create\n");
            free(src);
            if (fd2 >= 0)
                close(fd2);
            close(fd);
            return 8;
        }
        pin_thread_if_needed("FC_TX_CORE");
        for (i = 0; duration_sec > 0 ? (now_sec() - begin) < (double)duration_sec : i < rounds; i++) {
            uint32_t need_seq = (uint32_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
            c.req_seq = atomic_fetch_add_explicit(&cq.req_seq, need_seq, memory_order_relaxed);
            err = fc_runtime_client_remote_write_unreliable(&c, &m, src, payload_bytes);
            if (err != FC_RUNTIME_OK) {
                printf("FAIL: write round=%d err=%d\n", i, err);
                atomic_store_explicit(&cq.tx_done, 1, memory_order_release);
                pthread_join(ctrl_thread, NULL);
                free(src);
                if (fd2 >= 0)
                    close(fd2);
                close(fd);
                return 8;
            }
            total_payload += payload_bytes;
            total_payload_pkts += need_seq;
            atomic_store_explicit(&cq.produced_rounds, (uint32_t)(i + 1), memory_order_release);
        }
        atomic_store_explicit(&cq.tx_done, 1, memory_order_release);
        pthread_join(ctrl_thread, NULL);
        err = atomic_load_explicit(&cq.ctrl_err, memory_order_acquire);
        c.req_seq = atomic_load_explicit(&cq.req_seq, memory_order_acquire);
        commit_soft_fail += cq.commit_soft_fail;
        retry_commit += cq.retry_commit;
        retry_query += cq.retry_query;
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: commit_dual ctrl err=%d\n", err);
            free(src);
            if (fd2 >= 0)
                close(fd2);
            close(fd);
            return 8;
        }
        end = now_sec();
        rounds = i;
        goto after_rounds;
    }

    for (i = 0; duration_sec > 0 ? (now_sec() - begin) < (double)duration_sec : i < rounds; i++) {
        uint32_t alloc_bytes = payload_bytes;
        if (!single_alloc && pull_reliable) {
            uint16_t data_chunks = (uint16_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
            uint32_t bitmap_blocks = (uint32_t)((data_chunks + FC_BITMAP_BLOCK_BITS - 1) / FC_BITMAP_BLOCK_BITS);
            alloc_bytes = (uint32_t)(((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX) * FC_RUNTIME_DATA_MAX
                                     + bitmap_blocks * FC_RUNTIME_DATA_MAX);
        }
        if (!single_alloc) {
            err = fc_runtime_client_remote_malloc(&c, peer_ip6, alloc_bytes, ack_window, &m);
            if (err != FC_RUNTIME_OK) {
                printf("FAIL: remote malloc round=%d err=%d\n", i, err);
                free(src);
                close(fd);
                return 7;
            }
        }
        if (pull_reliable) {
            struct fc_runtime_remote_mem data_mem = m;
            uint16_t data_chunks = (uint16_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
            uint32_t bitmap_blocks = (uint32_t)((data_chunks + FC_BITMAP_BLOCK_BITS - 1) / FC_BITMAP_BLOCK_BITS);
            uint32_t bitmap_base = (uint32_t)(((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX) * FC_RUNTIME_DATA_MAX);
            uint8_t bm[FC_RUNTIME_DATA_MAX];
            uint8_t done = 1;

            data_mem.size = payload_bytes;
            data_mem.total_chunks = data_chunks;

            if (pull_dual) {
                pthread_t tx_thread;
                pthread_t ctrl_thread;
                struct pull_dual_shared shared;

                memset(&shared, 0, sizeof(shared));
                shared.tx_client = &c;
                shared.ctrl_client = &c2;
                shared.mem = m;
                shared.data_mem = data_mem;
                shared.src = src;
                shared.payload_bytes = payload_bytes;
                shared.data_chunks = data_chunks;
                shared.bitmap_blocks = bitmap_blocks;
                shared.bitmap_base = bitmap_base;
                shared.pull_verify_max = pull_verify_max;
                atomic_init(&shared.tx_sent_chunks, 0);
                atomic_init(&shared.req_seq, c.req_seq);
                atomic_init(&shared.tx_done, 0);
                atomic_init(&shared.tx_err, FC_RUNTIME_OK);
                atomic_init(&shared.ctrl_err, FC_RUNTIME_OK);

                if (pthread_create(&tx_thread, NULL, pull_tx_thread_main, &shared) != 0 ||
                    pthread_create(&ctrl_thread, NULL, pull_ctrl_thread_main, &shared) != 0) {
                    printf("FAIL: pthread_create round=%d\n", i);
                    fc_runtime_client_free(&c, &m);
                    free(src);
                    if (fd2 >= 0)
                        close(fd2);
                    close(fd);
                    return 8;
                }
                pthread_join(tx_thread, NULL);
                pthread_join(ctrl_thread, NULL);
                c.req_seq = atomic_load_explicit(&shared.req_seq, memory_order_acquire);

                if (atomic_load_explicit(&shared.tx_err, memory_order_acquire) != FC_RUNTIME_OK ||
                    atomic_load_explicit(&shared.ctrl_err, memory_order_acquire) != FC_RUNTIME_OK) {
                    done = 0;
                    printf("FAIL: pull_dual round=%d tx_err=%d ctrl_err=%d\n", i,
                           atomic_load_explicit(&shared.tx_err, memory_order_acquire),
                           atomic_load_explicit(&shared.ctrl_err, memory_order_acquire));
                    fc_runtime_client_free(&c, &m);
                    free(src);
                    if (fd2 >= 0)
                        close(fd2);
                    close(fd);
                    return 8;
                }
            } else {
                err = fc_runtime_client_remote_write_unreliable(&c, &data_mem, src, payload_bytes);
                if (err != FC_RUNTIME_OK) {
                    printf("FAIL: write_unrel round=%d err=%d\n", i, err);
                    fc_runtime_client_free(&c, &m);
                    free(src);
                    close(fd);
                    return 8;
                }

                done = 1;
                if (async_bitmap) {
                    uint16_t *missing = malloc((size_t)data_chunks * sizeof(uint16_t));
                    if (!missing) {
                        printf("FAIL: missing queue alloc round=%d\n", i);
                        fc_runtime_client_free(&c, &m);
                        free(src);
                        close(fd);
                        return 8;
                    }
                    for (uint16_t vr = 0; vr < pull_verify_max; vr++) {
                        uint32_t miss_n = 0;
                        uint32_t blk;
                        for (blk = 0; blk < bitmap_blocks; blk++) {
                            uint32_t c0 = blk * FC_BITMAP_BLOCK_BITS;
                            uint32_t c1 = c0 + FC_BITMAP_BLOCK_BITS;
                            if (c1 > data_chunks)
                                c1 = data_chunks;
                            err = fc_runtime_client_remote_read(&c, &m, bitmap_base + blk * FC_RUNTIME_DATA_MAX,
                                                                FC_RUNTIME_DATA_MAX, bm);
                            if (err != FC_RUNTIME_OK) {
                                continue;
                            }
                            for (uint32_t cidx = c0; cidx < c1; cidx++) {
                                if (!bit_is_set(bm, cidx - c0))
                                    missing[miss_n++] = (uint16_t)cidx;
                            }
                        }
                        if (miss_n == 0) {
                            done = 1;
                            break;
                        }
                        done = 0;
                        for (uint32_t mi = 0; mi < miss_n; mi++) {
                            err = fc_runtime_client_remote_write_chunk_unreliable(&c, &data_mem, src,
                                                                                   payload_bytes, missing[mi]);
                            if (err != FC_RUNTIME_OK) {
                                printf("FAIL: async repair round=%d err=%d\n", i, err);
                                fc_runtime_client_free(&c, &m);
                                free(missing);
                                free(src);
                                close(fd);
                                return 8;
                            }
                        }
                    }
                    free(missing);
                } else {
                    for (uint32_t blk = 0; blk < bitmap_blocks; blk++) {
                        uint32_t c0 = blk * FC_BITMAP_BLOCK_BITS;
                        uint32_t c1 = c0 + FC_BITMAP_BLOCK_BITS;
                        uint8_t blk_done = 0;
                        if (c1 > data_chunks)
                            c1 = data_chunks;

                        err = fc_runtime_client_remote_read(&c, &m, bitmap_base + blk * FC_RUNTIME_DATA_MAX,
                                                            FC_RUNTIME_DATA_MAX, bm);
                        if (err == FC_RUNTIME_OK) {
                            blk_done = 1;
                            for (uint32_t cidx = c0; cidx < c1; cidx++) {
                                if (!bit_is_set(bm, cidx - c0)) {
                                    blk_done = 0;
                                    break;
                                }
                            }
                        }

                        if (!blk_done) {
                            uint16_t retry;
                            for (retry = 0; retry < pull_verify_max; retry++) {
                                err = resend_missing_ranges(&c, &data_mem, src, payload_bytes, bm, c0, c1, NULL);
                                if (err != FC_RUNTIME_OK) {
                                    printf("FAIL: write_chunk_unrel round=%d blk=%u err=%d\n", i, blk, err);
                                    fc_runtime_client_free(&c, &m);
                                    free(src);
                                    close(fd);
                                    return 8;
                                }
                                err = fc_runtime_client_remote_read(&c, &m, bitmap_base + blk * FC_RUNTIME_DATA_MAX,
                                                                    FC_RUNTIME_DATA_MAX, bm);
                                if (err != FC_RUNTIME_OK)
                                    continue;
                                blk_done = 1;
                                for (uint32_t cidx = c0; cidx < c1; cidx++) {
                                    if (!bit_is_set(bm, cidx - c0)) {
                                        blk_done = 0;
                                        break;
                                    }
                                }
                                if (blk_done)
                                    break;
                            }
                        }

                        if (!blk_done) {
                            done = 0;
                            break;
                        }
                    }
                }
            }
            if (!done) {
                printf("FAIL: pull_reliable_incomplete round=%d\n", i);
                fc_runtime_client_free(&c, &m);
                free(src);
                close(fd);
                return 8;
            }
        } else {
            if (commit_query) {
                uint32_t contiguous = 0;
                struct fc_runtime_query_result qr;
                uint16_t total_chunks = (uint16_t)((payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
                int do_commit;
                uint64_t retry_before = c.stat_retry;
                err = fc_runtime_client_remote_write_unreliable(&c, &m, src, payload_bytes);
                retry_write += (c.stat_retry - retry_before);
                if (err == FC_RUNTIME_OK)
                    bytes_since_commit += payload_bytes;
                do_commit = (epoch_bytes > 0) ? (bytes_since_commit >= epoch_bytes)
                                              : (((uint32_t)i % commit_interval) == 0);
                if (err == FC_RUNTIME_OK && do_commit) {
                    if (ctrl_tcp) {
                        struct fc_ctrl_tcp_resp ctrl_resp;
                        err = ctrl_tcp_roundtrip(&ctrlc, FC_CTRL_TCP_OP_COMMIT,
                                                 &m,
                                                 (uint16_t)(total_chunks == 0 ? 0 : (total_chunks - 1)),
                                                 (uint32_t)i,
                                                 &ctrl_resp);
                    } else {
                        retry_before = c.stat_retry;
                        err = fc_runtime_client_remote_commit(&c, &m, (uint16_t)(i & 0xffffu),
                                                              (uint16_t)(total_chunks == 0 ? 0 : (total_chunks - 1)),
                                                              &contiguous);
                        retry_commit += (c.stat_retry - retry_before);
                    }
                    if (err == FC_RUNTIME_OK && epoch_bytes > 0)
                        bytes_since_commit = 0;
                }
                if (err == FC_RUNTIME_ERANGE || err == FC_RUNTIME_ENOTFOUND) {
                    commit_soft_fail++;
                    err = FC_RUNTIME_OK;
                }
                if (err == FC_RUNTIME_OK && ((uint32_t)i % query_interval) == 0) {
                    if (ctrl_tcp) {
                        struct fc_ctrl_tcp_resp ctrl_resp;
                        err = ctrl_tcp_roundtrip(&ctrlc, FC_CTRL_TCP_OP_QUERY,
                                                 &m,
                                                 0,
                                                 (uint32_t)i,
                                                 &ctrl_resp);
                        if (err == FC_RUNTIME_OK && ctrl_repair && do_commit && ctrl_resp.missing_nr > 0) {
                            uint32_t rr;
                            for (rr = 0; rr < ctrl_repair_max_rounds && err == FC_RUNTIME_OK; rr++) {
                                repair_rounds++;
                                err = resend_missing_ctrl_ranges(&c, &m, src, payload_bytes, &ctrl_resp, &repair_chunks);
                                if (err != FC_RUNTIME_OK)
                                    break;
                                err = ctrl_tcp_roundtrip(&ctrlc, FC_CTRL_TCP_OP_QUERY,
                                                         &m,
                                                         0,
                                                         (uint32_t)i,
                                                         &ctrl_resp);
                                if (err == FC_RUNTIME_OK && ctrl_resp.missing_nr == 0)
                                    break;
                            }
                            if (err == FC_RUNTIME_OK && ctrl_resp.missing_nr > 0) {
                                repair_fail_rounds++;
                                err = FC_RUNTIME_ERANGE;
                            }
                        }
                    } else {
                        retry_before = c.stat_retry;
                        err = fc_runtime_client_remote_query(&c, &m, &qr);
                        retry_query += (c.stat_retry - retry_before);
                    }
                    if (err == FC_RUNTIME_ERANGE || err == FC_RUNTIME_ENOTFOUND) {
                        commit_soft_fail++;
                        err = FC_RUNTIME_OK;
                    }
                }
                if (err == FC_RUNTIME_OK && strict_verify) {
                    err = verify_remote_payload(&c, &m, src, payload_bytes);
                }
            } else {
                err = unreliable ?
                      fc_runtime_client_remote_write_unreliable(&c, &m, src, payload_bytes) :
                      fc_runtime_client_write(&c, &m, src, payload_bytes);
            }
        }
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: write round=%d err=%d\n", i, err);
            if (!single_alloc)
                fc_runtime_client_free(&c, &m);
            free(src);
            close(fd);
            return 8;
        }
        if (!single_alloc) {
            err = fc_runtime_client_free(&c, &m);
            if (err != FC_RUNTIME_OK) {
                printf("FAIL: free round=%d err=%d\n", i, err);
                free(src);
                close(fd);
                return 9;
            }
        }
        total_payload += payload_bytes;
        total_payload_pkts += ((uint64_t)payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX;
        if (strict_verify) {
            for (uint32_t si = 0; si < payload_bytes; si++)
                src[si] = (uint8_t)((si + (uint32_t)(i + 1)) & 0xff);
        }
    }
    end = now_sec();
    rounds = i;
after_rounds:

    if (single_alloc) {
        err = fc_runtime_client_free(&c, &m);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: free once err=%d\n", err);
            free(src);
            close(fd);
            return 9;
        }
    }

    dur = end - begin;
    printf("peer=%s:%d payload_bytes=%u rounds=%d ack_window=%u time=%.6f sec\n",
           peer_ip_str, port, payload_bytes, rounds, ack_window, dur);
    printf("payload throughput: %.3f Gbps, %.3f Mpps(payload-pkt)\n",
           (double)total_payload * 8.0 / dur / 1e9,
           (double)total_payload_pkts / dur / 1e6);
    printf("mode: %s\n", pull_reliable ? (pull_dual ? "pull_reliable_dual(write+read split)"
                                                    : "pull_reliable(unrel_write+remote_read_bitmap)")
                                       : (commit_query ? (commit_dual ? "commit_query_dual(data/control split)"
                                                                      : (ctrl_tcp ? "commit_query_hybrid(udp-data+tcp-ctrl)"
                                                                                  : "commit_query(write+commit+query)"))
                                                       : (unreliable ? "unreliable_write(no-ack)" : "reliable_write")));
    if (ctrl_tcp)
        printf("control plane: tcp port=%d\n", ctrl_tcp_port);
    printf("alloc strategy: %s\n", single_alloc ? "single_malloc_final_free" : "malloc_free_per_round");
    if (commit_query)
        printf("commit trigger: %s\n", epoch_bytes > 0 ? "epoch_bytes" : "round_interval");
    if (ctrl_tcp && ctrl_repair)
        printf("control repair: enabled (query->ranges->retransmit)\n");
    if (ctrl_tcp && ctrl_repair)
        printf("control repair max rounds: %u\n", ctrl_repair_max_rounds);
    printf("wire observed: tx_pkts=%" PRIu64 " rx_pkts=%" PRIu64 " tx=%.3f Gbps rx=%.3f Gbps\n",
           xctx.tx_pkts, xctx.rx_pkts,
           (double)xctx.tx_bytes * 8.0 / dur / 1e9,
           (double)xctx.rx_bytes * 8.0 / dur / 1e9);
    fc_runtime_client_get_stats(&c, &st);
    retx_total = st.retx_fast + st.retx_recover;
    printf("runtime stats: retry=%" PRIu64 " timeout_err=%" PRIu64
           " mismatch_err=%" PRIu64 " rx_err=%" PRIu64 " pending_busy=%" PRIu64
           " retx_fast=%" PRIu64 " retx_recover=%" PRIu64
           " recover_round=%" PRIu64 " retx_ratio=%.4f\n",
           st.retry, st.timeout_err, st.mismatch_err, st.rx_err, st.pending_busy,
           st.retx_fast, st.retx_recover, st.recover_round,
           total_payload_pkts ? (double)retx_total / (double)total_payload_pkts : 0.0);
    if (commit_query)
        printf("commit/query soft-fail rounds: %" PRIu64 "\n", commit_soft_fail);
    if (commit_query)
        printf("retry split: write=%" PRIu64 " commit=%" PRIu64 " query=%" PRIu64 "\n",
               retry_write, retry_commit, retry_query);
    if (ctrl_tcp && ctrl_repair)
        printf("repair chunks: %" PRIu64 "\n", repair_chunks);
    if (ctrl_tcp && ctrl_repair)
        printf("repair rounds: %" PRIu64 " fail_rounds: %" PRIu64 "\n",
               repair_rounds, repair_fail_rounds);

    free(src);
    ctrl_tcp_close(&ctrlc);
    if (fd2 >= 0)
        close(fd2);
    close(fd);
    return 0;
}
