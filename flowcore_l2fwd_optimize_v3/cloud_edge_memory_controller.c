#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <rte_cycles.h>
#include <rte_eal.h>

#include "runtime.h"
#include "vmmu_api.h"

#define MAX_UAV 128

struct uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    int32_t px;
    int32_t py;
    int32_t pz;
    uint32_t battery_pct;
    uint64_t cmd_ts_us;
    uint64_t state_ts_us;
};

struct cloud_cmd {
    uint32_t uav_id;
    uint32_t round_id;
    int16_t vx;
    int16_t vy;
    int16_t vz;
    int16_t yaw_rate;
    uint64_t cmd_ts_us;
};

struct udp_exchange_ctx {
    int fd;
    uint32_t timeout_ms;
};

static uint64_t now_us(void)
{
    return rte_get_timer_cycles() * 1000000ull / rte_get_timer_hz();
}

static int mock_exchange(const uint8_t *tx_payload,
                         uint16_t tx_len,
                         uint8_t *rx_payload,
                         uint16_t *rx_len,
                         uint32_t timeout_ms,
                         void *arg)
{
    uint8_t tmp[FC_RUNTIME_PAYLOAD_LEN];
    int should_reply;
    (void)timeout_ms;
    (void)arg;

    if (!tx_payload || !rx_payload || !rx_len || tx_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;
    memcpy(tmp, tx_payload, FC_RUNTIME_PAYLOAD_LEN);
    if (!fc_runtime_is_packet(tmp, FC_RUNTIME_PAYLOAD_LEN))
        return -1;
    should_reply = fc_runtime_handle(tmp, FC_RUNTIME_PAYLOAD_LEN);
    if (should_reply) {
        memcpy(rx_payload, tmp, FC_RUNTIME_PAYLOAD_LEN);
        *rx_len = FC_RUNTIME_PAYLOAD_LEN;
    } else {
        *rx_len = 0;
    }
    return 0;
}

static int create_udp_socket(const char *peer_ip, int port)
{
    struct sockaddr_in sa;
    int fd;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, peer_ip, &sa.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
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
    ssize_t n;
    int to_ms;

    if (!ctx || ctx->fd < 0 || !tx_payload || !rx_payload || !rx_len)
        return -1;

    n = send(ctx->fd, tx_payload, tx_len, 0);
    if (n != (ssize_t)tx_len)
        return -1;

    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = ctx->fd;
    pfd.events = POLLIN;
    to_ms = (int)(timeout_ms ? timeout_ms : ctx->timeout_ms);
    if (poll(&pfd, 1, to_ms) <= 0)
        return -1;

    n = recv(ctx->fd, rx_payload, FC_RUNTIME_PAYLOAD_LEN, 0);
    if (n <= 0 || n > FC_RUNTIME_PAYLOAD_LEN)
        return -1;
    *rx_len = (uint16_t)n;
    return 0;
}

static int ip_for_idx(uint32_t idx, uint8_t out[16])
{
    if (!out)
        return -1;
    memset(out, 0, 16);
    out[0] = 0xfc;
    out[15] = (uint8_t)(0x30u + (idx % 200u));
    return 0;
}

static void calc_cmd(const struct uav_state *s, struct cloud_cmd *c)
{
    int32_t tx = 0;
    int32_t ty = 0;
    int32_t tz = 100;
    int32_t dx = tx - s->px;
    int32_t dy = ty - s->py;
    int32_t dz = tz - s->pz;

    c->uav_id = s->uav_id;
    c->round_id = s->round_id;
    c->vx = (int16_t)(dx / 8);
    c->vy = (int16_t)(dy / 8);
    c->vz = (int16_t)(dz / 8);
    if (c->vx > 20)
        c->vx = 20;
    if (c->vx < -20)
        c->vx = -20;
    if (c->vy > 20)
        c->vy = 20;
    if (c->vy < -20)
        c->vy = -20;
    if (c->vz > 20)
        c->vz = 20;
    if (c->vz < -20)
        c->vz = -20;
    c->yaw_rate = (int16_t)((s->uav_id % 2u) ? 2 : -2);
    c->cmd_ts_us = now_us();
}

int main(int argc, char **argv)
{
    char *eal_argv[] = {
        "cloud-edge-memory-controller-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", "1", "-n", "1"
    };
    uint8_t peer_ip16[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30};
    const char *mode = "mock";
    const char *peer_ip4 = "127.0.0.1";
    int peer_port = 9000;
    uint32_t uav_n = 8;
    uint32_t rounds = 200;
    uint32_t sleep_us = 0;
    struct udp_exchange_ctx udp_ctx;
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t *state_ptrs = NULL;
    vmmu_ptr_t *cmd_ptrs = NULL;
    uint64_t loop_lat_sum = 0;
    uint64_t loop_lat_max = 0;
    uint64_t read_ok = 0;
    uint64_t write_ok = 0;
    int rc = 0;

    memset(&udp_ctx, 0, sizeof(udp_ctx));
    udp_ctx.fd = -1;
    udp_ctx.timeout_ms = 1000;

    if (argc > 1)
        uav_n = (uint32_t)strtoul(argv[1], NULL, 10);
    if (argc > 2)
        rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (argc > 3)
        mode = argv[3];
    if (argc > 4)
        peer_ip4 = argv[4];
    if (argc > 5)
        peer_port = atoi(argv[5]);
    if (argc > 6)
        sleep_us = (uint32_t)strtoul(argv[6], NULL, 10);

    if (uav_n == 0 || uav_n > MAX_UAV || rounds == 0) {
        printf("usage: %s [uav_count<=128] [rounds] [mock|udp] [peer_ip4] [udp_port] [sleep_us]\n", argv[0]);
        return 1;
    }

    if (rte_eal_init((int)(sizeof(eal_argv) / sizeof(eal_argv[0])), eal_argv) < 0) {
        printf("FAIL: rte_eal_init\n");
        return 2;
    }

    if (strcmp(mode, "mock") == 0) {
        if (fc_runtime_init(64ull * 1024ull * 1024ull, 0) != 0) {
            printf("FAIL: fc_runtime_init\n");
            return 3;
        }
        h = vmmu_open(mock_exchange, NULL, peer_ip16, 0x3000ull, 1, 64, 1000);
    } else if (strcmp(mode, "udp") == 0) {
        udp_ctx.fd = create_udp_socket(peer_ip4, peer_port);
        if (udp_ctx.fd < 0) {
            printf("FAIL: create_udp_socket %s:%d err=%d\n", peer_ip4, peer_port, errno);
            return 4;
        }
        h = vmmu_open(udp_exchange, &udp_ctx, peer_ip16, 0x3000ull, 1, 64, 1000);
    } else {
        printf("FAIL: mode must be mock or udp\n");
        return 5;
    }
    if (!h) {
        printf("FAIL: vmmu_open\n");
        rc = 6;
        goto out;
    }

    state_ptrs = calloc(uav_n, sizeof(*state_ptrs));
    cmd_ptrs = calloc(uav_n, sizeof(*cmd_ptrs));
    if (!state_ptrs || !cmd_ptrs) {
        printf("FAIL: alloc ptr arrays\n");
        rc = 7;
        goto out;
    }

    for (uint32_t i = 0; i < uav_n; i++) {
        uint8_t ip[16];
        vmmu_ipv6_token_t tok = 0x3000ull + (uint64_t)i;
        if (ip_for_idx(i, ip) != 0) {
            rc = 8;
            goto out;
        }
        if (vmmu_bind_peer(h, tok, ip) != FC_RUNTIME_OK ||
            vmmu_malloc_on(h, tok, (uint32_t)sizeof(struct uav_state), &state_ptrs[i]) != FC_RUNTIME_OK ||
            vmmu_malloc_on(h, tok, (uint32_t)sizeof(struct cloud_cmd), &cmd_ptrs[i]) != FC_RUNTIME_OK) {
            printf("FAIL: bind/malloc_on i=%u\n", i);
            rc = 9;
            goto out;
        }
    }

    for (uint32_t r = 1; r <= rounds; r++) {
        for (uint32_t i = 0; i < uav_n; i++) {
            struct uav_state s;
            struct cloud_cmd c;
            vmmu_commit_token_t tok;
            uint64_t t0 = now_us();

            if (vmmu_load(h, state_ptrs[i], 0, (uint8_t *)&s, (uint32_t)sizeof(s)) != FC_RUNTIME_OK) {
                printf("FAIL: load state i=%u r=%u\n", i, r);
                rc = 10;
                goto out;
            }
            read_ok++;

            s.uav_id = i;
            s.round_id = r;
            calc_cmd(&s, &c);
            if (vmmu_store(h, cmd_ptrs[i], 0, (const uint8_t *)&c, (uint32_t)sizeof(c)) != FC_RUNTIME_OK ||
                vmmu_commit(h, cmd_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, cmd_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: write cmd i=%u r=%u\n", i, r);
                rc = 11;
                goto out;
            }
            write_ok++;

            {
                uint64_t lat = now_us() - t0;
                loop_lat_sum += lat;
                if (lat > loop_lat_max)
                    loop_lat_max = lat;
            }
        }
        if (sleep_us)
            usleep(sleep_us);
    }

    printf("RESULT: OK\n");
    printf("METRIC mode=%s\n", mode);
    printf("METRIC uav_count=%u\n", uav_n);
    printf("METRIC rounds=%u\n", rounds);
    printf("METRIC read_ok=%lu\n", (unsigned long)read_ok);
    printf("METRIC write_ok=%lu\n", (unsigned long)write_ok);
    printf("METRIC loop_avg_us=%.2f\n",
           (double)loop_lat_sum / (double)((uint64_t)uav_n * (uint64_t)rounds));
    printf("METRIC loop_max_us=%lu\n", (unsigned long)loop_lat_max);

out:
    if (state_ptrs && cmd_ptrs && h) {
        for (uint32_t i = 0; i < uav_n; i++) {
            if (state_ptrs[i].hi || state_ptrs[i].lo)
                (void)vmmu_free(h, state_ptrs[i]);
            if (cmd_ptrs[i].hi || cmd_ptrs[i].lo)
                (void)vmmu_free(h, cmd_ptrs[i]);
        }
    }
    free(state_ptrs);
    free(cmd_ptrs);
    if (h)
        vmmu_close(h);
    if (strcmp(mode, "mock") == 0)
        fc_runtime_fini();
    if (udp_ctx.fd >= 0)
        close(udp_ctx.fd);
    return rc;
}
