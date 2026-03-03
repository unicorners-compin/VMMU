#include <arpa/inet.h>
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

#include "fast_proto.h"

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int bit_test(const uint8_t *bm, uint32_t i)
{
    return (bm[i / 8u] & (uint8_t)(1u << (i % 8u))) != 0;
}

static void bit_set(uint8_t *bm, uint32_t i)
{
    bm[i / 8u] |= (uint8_t)(1u << (i % 8u));
}

static uint16_t build_missing_ranges(const uint8_t *bm, uint32_t total_pkts, struct fast_range *out)
{
    uint16_t n = 0;
    uint32_t i = 0;
    while (i < total_pkts && n < FAST_NACK_MAX_RANGES) {
        uint32_t s, e;
        while (i < total_pkts && bit_test(bm, i))
            i++;
        if (i >= total_pkts)
            break;
        s = i;
        e = i;
        while (i + 1 < total_pkts && !bit_test(bm, i + 1))
            i++, e = i;
        out[n].start = htonl(s);
        out[n].end = htonl(e);
        n++;
        i++;
    }
    return n;
}

int main(int argc, char **argv)
{
    const char *bind_ip = "0.0.0.0";
    int port = 40010;
    int fd;
    struct sockaddr_in sa;
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    uint8_t pkt[FAST_PKT_SIZE];
    struct fast_hdr *h = (struct fast_hdr *)pkt;
    uint8_t *bitmap = NULL;
    uint32_t bitmap_bytes = 0;
    uint32_t total_pkts = 0;
    uint32_t total_bytes = 0;
    uint32_t got_pkts = 0;
    uint32_t session_id = 0;
    double t0 = 0.0;
    double last_nack = 0.0;
    int completed = 0;
    double done_time = 0.0;

    if (argc > 1)
        bind_ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, bind_ip, &sa.sin_addr) != 1) {
        close(fd);
        return 2;
    }
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        perror("bind");
        close(fd);
        return 3;
    }

    printf("fast_rx listen %s:%d\n", bind_ip, port);
    for (;;) {
        struct pollfd pfd;
        ssize_t n;
        double now;
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 2) > 0) {
            n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&peer, &peer_len);
            if (n < (ssize_t)sizeof(struct fast_hdr))
                continue;
            if (ntohl(h->magic) != FAST_PROTO_MAGIC || h->version != FAST_PROTO_VERSION)
                continue;
            if (h->type == FAST_PKT_DATA) {
                uint32_t seq = ntohl(h->seq);
                if (session_id == 0) {
                    session_id = ntohl(h->session_id);
                    total_pkts = ntohl(h->total_pkts);
                    total_bytes = ntohl(h->total_bytes);
                    bitmap_bytes = (total_pkts + 7u) / 8u;
                    bitmap = (uint8_t *)calloc(1, bitmap_bytes);
                    if (!bitmap)
                        break;
                    t0 = now_sec();
                }
                if (seq < total_pkts && !bit_test(bitmap, seq)) {
                    bit_set(bitmap, seq);
                    got_pkts++;
                }
            } else if (h->type == FAST_PKT_FIN) {
                uint8_t out[FAST_PKT_SIZE];
                struct fast_hdr *oh = (struct fast_hdr *)out;
                memset(out, 0, sizeof(out));
                oh->magic = htonl(FAST_PROTO_MAGIC);
                oh->version = FAST_PROTO_VERSION;
                oh->type = (got_pkts == total_pkts && total_pkts > 0) ? FAST_PKT_FINACK : FAST_PKT_NACK;
                oh->session_id = h->session_id;
                oh->total_pkts = h->total_pkts;
                oh->total_bytes = h->total_bytes;
                if (oh->type == FAST_PKT_NACK) {
                    oh->range_nr = htons(build_missing_ranges(bitmap, total_pkts, oh->ranges));
                }
                sendto(fd, out, sizeof(out), 0, (struct sockaddr *)&peer, peer_len);
            }
        }

        if (total_pkts == 0)
            continue;
        now = now_sec();
        if (!completed && got_pkts == total_pkts) {
            double dt = now - t0;
            double gbps = (double)total_bytes * 8.0 / dt / 1e9;
            printf("fast_rx done bytes=%u pkts=%u time=%.6f throughput=%.3f Gbps\n",
                   total_bytes, total_pkts, dt, gbps);
            fflush(stdout);
            completed = 1;
            done_time = now;
        }
        if (completed && (now - done_time) > 2.0)
            break;
        if (now - last_nack >= 0.005) {
            uint8_t out[FAST_PKT_SIZE];
            struct fast_hdr *oh = (struct fast_hdr *)out;
            memset(out, 0, sizeof(out));
            oh->magic = htonl(FAST_PROTO_MAGIC);
            oh->version = FAST_PROTO_VERSION;
            oh->type = FAST_PKT_NACK;
            oh->session_id = htonl(session_id);
            oh->total_pkts = htonl(total_pkts);
            oh->total_bytes = htonl(total_bytes);
            oh->range_nr = htons(build_missing_ranges(bitmap, total_pkts, oh->ranges));
            sendto(fd, out, sizeof(out), 0, (struct sockaddr *)&peer, peer_len);
            last_nack = now;
        }
    }

    free(bitmap);
    close(fd);
    return 0;
}
