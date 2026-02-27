#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "runtime.h"
#include "runtime_client.h"

#define FC_UDP_PENDING_MAX 1024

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
    int fd;
    struct sockaddr_in peer;
    struct udp_exchange_ctx xctx;
    struct fc_runtime_client c;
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
    if (getenv("FC_UDP_BENCH_DEBUG"))
        g_udp_debug = 1;
    if (getenv("FC_UNRELIABLE_WRITE"))
        unreliable = 1;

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

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 2;
    }
    {
        int sz = 16 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    }

    memset(&peer, 0, sizeof(peer));
    peer.sin_family = AF_INET;
    peer.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, peer_ip_str, &peer.sin_addr) != 1) {
        printf("FAIL: invalid peer ip: %s\n", peer_ip_str);
        close(fd);
        return 3;
    }
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer)) < 0) {
        perror("connect");
        close(fd);
        return 4;
    }

    memset(&xctx, 0, sizeof(xctx));
    xctx.fd = fd;
    xctx.timeout_ms = 1000;

    err = fc_runtime_client_init(&c, udp_exchange, &xctx, 1000);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: client init %d\n", err);
        close(fd);
        return 5;
    }
    {
        uint16_t sid = (uint16_t)(((uint32_t)getpid() ^ (uint32_t)time(NULL)) & 0xffffu);
        if (sid == 0)
            sid = 1;
        fc_runtime_client_set_session(&c, sid);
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
    begin = now_sec();
    for (i = 0; duration_sec > 0 ? (now_sec() - begin) < (double)duration_sec : i < rounds; i++) {
        err = fc_runtime_client_remote_malloc(&c, peer_ip6, payload_bytes, ack_window, &m);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: remote malloc round=%d err=%d\n", i, err);
            free(src);
            close(fd);
            return 7;
        }
        err = unreliable ?
              fc_runtime_client_remote_write_unreliable(&c, &m, src, payload_bytes) :
              fc_runtime_client_write(&c, &m, src, payload_bytes);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: write round=%d err=%d\n", i, err);
            fc_runtime_client_free(&c, &m);
            free(src);
            close(fd);
            return 8;
        }
        err = fc_runtime_client_free(&c, &m);
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: free round=%d err=%d\n", i, err);
            free(src);
            close(fd);
            return 9;
        }
        total_payload += payload_bytes;
        total_payload_pkts += ((uint64_t)payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX;
    }
    end = now_sec();
    rounds = i;

    dur = end - begin;
    printf("peer=%s:%d payload_bytes=%u rounds=%d ack_window=%u time=%.6f sec\n",
           peer_ip_str, port, payload_bytes, rounds, ack_window, dur);
    printf("payload throughput: %.3f Gbps, %.3f Mpps(payload-pkt)\n",
           (double)total_payload * 8.0 / dur / 1e9,
           (double)total_payload_pkts / dur / 1e6);
    printf("mode: %s\n", unreliable ? "unreliable_write(no-ack)" : "reliable_write");
    printf("wire observed: tx_pkts=%" PRIu64 " rx_pkts=%" PRIu64 " tx=%.3f Gbps rx=%.3f Gbps\n",
           xctx.tx_pkts, xctx.rx_pkts,
           (double)xctx.tx_bytes * 8.0 / dur / 1e9,
           (double)xctx.rx_bytes * 8.0 / dur / 1e9);
    fc_runtime_client_get_stats(&c, &st);
    retx_total = st.retx_fast + st.retx_recover;
    printf("runtime stats: retry=%" PRIu64 " timeout_err=%" PRIu64
           " retx_fast=%" PRIu64 " retx_recover=%" PRIu64
           " recover_round=%" PRIu64 " retx_ratio=%.4f\n",
           st.retry, st.timeout_err, st.retx_fast, st.retx_recover, st.recover_round,
           total_payload_pkts ? (double)retx_total / (double)total_payload_pkts : 0.0);

    free(src);
    close(fd);
    return 0;
}
