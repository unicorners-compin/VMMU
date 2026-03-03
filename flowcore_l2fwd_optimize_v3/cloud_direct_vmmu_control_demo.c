#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_cycles.h>
#include <rte_eal.h>

#include "runtime.h"
#include "vmmu_api.h"

#define MAX_UAV 128

struct uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    int32_t x;
    int32_t y;
    uint32_t battery_pct;
    uint64_t ts_us;
};

struct control_cmd {
    uint32_t uav_id;
    uint32_t round_id;
    int32_t target_x;
    int32_t target_y;
    uint32_t speed_lvl;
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

static int ip_for_idx(uint32_t idx, uint8_t out[16])
{
    if (!out)
        return -1;
    memset(out, 0, 16);
    out[0] = 0xfc;
    out[15] = (uint8_t)(0x10u + (idx % 200u));
    return 0;
}

static void calc_cmd(const struct uav_state *s, struct control_cmd *c)
{
    c->uav_id = s->uav_id;
    c->round_id = s->round_id;
    c->target_x = s->x + 3;
    c->target_y = s->y + ((s->uav_id % 2u) ? -2 : 2);
    c->speed_lvl = (s->battery_pct > 30u) ? 2u : 1u;
}

int main(int argc, char **argv)
{
    char *eal_argv[] = {
        "cloud-direct-vmmu-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", "1", "-n", "1"
    };
    uint8_t default_peer[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
    uint32_t uav_n = 8;
    uint32_t rounds = 200;
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t *state_ptrs = NULL;
    vmmu_ptr_t *cmd_ptrs = NULL;
    struct uav_state *shadow_state = NULL;
    struct control_cmd *shadow_cmd = NULL;
    uint64_t total_loop_lat = 0;
    uint64_t max_loop_lat = 0;
    uint64_t commit_ok = 0;
    uint64_t commit_total = 0;
    int rc = 0;

    if (argc > 1)
        uav_n = (uint32_t)strtoul(argv[1], NULL, 10);
    if (argc > 2)
        rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (uav_n == 0 || uav_n > MAX_UAV || rounds == 0) {
        printf("usage: %s [uav_count<=128] [rounds]\n", argv[0]);
        return 1;
    }

    if (rte_eal_init((int)(sizeof(eal_argv) / sizeof(eal_argv[0])), eal_argv) < 0) {
        printf("FAIL: rte_eal_init\n");
        return 2;
    }
    if (fc_runtime_init(64ull * 1024ull * 1024ull, 0) != 0) {
        printf("FAIL: fc_runtime_init\n");
        return 3;
    }
    h = vmmu_open(mock_exchange, NULL, default_peer, 0x1000ull, 1, 64, 1000);
    if (!h) {
        printf("FAIL: vmmu_open\n");
        fc_runtime_fini();
        return 4;
    }

    state_ptrs = calloc(uav_n, sizeof(*state_ptrs));
    cmd_ptrs = calloc(uav_n, sizeof(*cmd_ptrs));
    shadow_state = calloc(uav_n, sizeof(*shadow_state));
    shadow_cmd = calloc(uav_n, sizeof(*shadow_cmd));
    if (!state_ptrs || !cmd_ptrs || !shadow_state || !shadow_cmd) {
        printf("FAIL: alloc\n");
        rc = 5;
        goto out;
    }

    for (uint32_t i = 0; i < uav_n; i++) {
        uint8_t ip[16];
        vmmu_ipv6_token_t tok = 0x1000ull + (uint64_t)i;
        if (ip_for_idx(i, ip) != 0) {
            rc = 6;
            goto out;
        }
        if (vmmu_bind_peer(h, tok, ip) != FC_RUNTIME_OK ||
            vmmu_malloc_on(h, tok, (uint32_t)sizeof(struct uav_state), &state_ptrs[i]) != FC_RUNTIME_OK ||
            vmmu_malloc_on(h, tok, (uint32_t)sizeof(struct control_cmd), &cmd_ptrs[i]) != FC_RUNTIME_OK) {
            printf("FAIL: bind/malloc_on i=%u\n", i);
            rc = 7;
            goto out;
        }
        shadow_state[i].uav_id = i;
        shadow_state[i].x = (int32_t)(i * 10u);
        shadow_state[i].y = (int32_t)(i * 3u);
        shadow_state[i].battery_pct = 100u;
    }

    for (uint32_t r = 0; r < rounds; r++) {
        for (uint32_t i = 0; i < uav_n; i++) {
            vmmu_commit_token_t tok;
            struct uav_state cur;
            uint64_t t0 = now_us();

            shadow_state[i].round_id = r;
            shadow_state[i].ts_us = t0;
            if (vmmu_store(h, state_ptrs[i], 0, (const uint8_t *)&shadow_state[i], (uint32_t)sizeof(shadow_state[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, state_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, state_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: state publish i=%u r=%u\n", i, r);
                rc = 8;
                goto out;
            }

            if (vmmu_load(h, state_ptrs[i], 0, (uint8_t *)&cur, (uint32_t)sizeof(cur)) != FC_RUNTIME_OK) {
                printf("FAIL: load state i=%u r=%u\n", i, r);
                rc = 9;
                goto out;
            }
            calc_cmd(&cur, &shadow_cmd[i]);
            if (vmmu_store(h, cmd_ptrs[i], 0, (const uint8_t *)&shadow_cmd[i], (uint32_t)sizeof(shadow_cmd[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, cmd_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, cmd_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: write cmd i=%u r=%u\n", i, r);
                rc = 10;
                goto out;
            }
            commit_ok++;
            commit_total++;

            shadow_state[i].x = shadow_cmd[i].target_x;
            shadow_state[i].y = shadow_cmd[i].target_y;
            if (shadow_state[i].battery_pct > 0u)
                shadow_state[i].battery_pct -= 1u;

            {
                uint64_t lat = now_us() - t0;
                total_loop_lat += lat;
                if (lat > max_loop_lat)
                    max_loop_lat = lat;
            }
        }
    }

    printf("RESULT: OK\n");
    printf("METRIC uav_count=%u\n", uav_n);
    printf("METRIC rounds=%u\n", rounds);
    printf("METRIC ops=%lu\n", (unsigned long)((uint64_t)uav_n * (uint64_t)rounds));
    printf("METRIC control_latency_avg_us=%.2f\n",
           ((double)total_loop_lat / (double)((uint64_t)uav_n * (uint64_t)rounds)));
    printf("METRIC control_latency_max_us=%lu\n", (unsigned long)max_loop_lat);
    printf("METRIC commit_success_rate=%.4f\n",
           (commit_total ? (100.0 * (double)commit_ok / (double)commit_total) : 0.0));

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
    free(shadow_state);
    free(shadow_cmd);
    if (h)
        vmmu_close(h);
    fc_runtime_fini();
    return rc;
}
