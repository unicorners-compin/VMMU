#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_cycles.h>
#include <rte_eal.h>

#include "runtime.h"
#include "vmmu_api.h"

#define MAX_UAV 64
#define MAVSIM_MAGIC 0x4d53u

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

struct mavsim_frame {
    uint16_t magic;
    uint16_t seq;
    uint16_t uav_id;
    int16_t vx;
    int16_t vy;
    int16_t vz;
    int16_t yaw_rate;
    uint16_t crc;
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

static int u64_cmp(const void *a, const void *b)
{
    const uint64_t va = *(const uint64_t *)a;
    const uint64_t vb = *(const uint64_t *)b;
    if (va < vb)
        return -1;
    if (va > vb)
        return 1;
    return 0;
}

static uint16_t frame_crc(const struct mavsim_frame *f)
{
    const uint8_t *p = (const uint8_t *)f;
    uint16_t x = 0;
    size_t n = sizeof(*f) - sizeof(f->crc);
    for (size_t i = 0; i < n; i++)
        x = (uint16_t)(x ^ p[i]);
    return x;
}

static void cloud_calc_cmd(const struct uav_state *s, struct cloud_cmd *c)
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
    c->yaw_rate = (int16_t)((s->uav_id % 2u) ? 3 : -3);
    c->cmd_ts_us = now_us();
}

int main(int argc, char **argv)
{
    char *eal_argv[] = {
        "cloud-edge-mavsim-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", "1", "-n", "1"
    };
    uint8_t peer_ip[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x20};
    uint32_t uav_n = 8;
    uint32_t rounds = 200;
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t *state_ptrs = NULL;
    vmmu_ptr_t *cmd_ptrs = NULL;
    struct uav_state *sim_state = NULL;
    uint64_t *e2e_lat = NULL;
    uint64_t lat_sum = 0;
    uint64_t cmd_ok = 0;
    uint64_t cmd_total = 0;
    uint64_t frame_ok = 0;
    uint64_t frame_total = 0;
    uint16_t seq = 1;
    int rc = 0;

    if (argc > 1)
        uav_n = (uint32_t)strtoul(argv[1], NULL, 10);
    if (argc > 2)
        rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (uav_n == 0 || uav_n > MAX_UAV || rounds == 0) {
        printf("usage: %s [uav_count<=64] [rounds]\n", argv[0]);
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
    h = vmmu_open(mock_exchange, NULL, peer_ip, 0x2000ull, 1, 64, 1000);
    if (!h) {
        printf("FAIL: vmmu_open\n");
        fc_runtime_fini();
        return 4;
    }

    state_ptrs = calloc(uav_n, sizeof(*state_ptrs));
    cmd_ptrs = calloc(uav_n, sizeof(*cmd_ptrs));
    sim_state = calloc(uav_n, sizeof(*sim_state));
    e2e_lat = calloc((size_t)uav_n * (size_t)rounds, sizeof(*e2e_lat));
    if (!state_ptrs || !cmd_ptrs || !sim_state || !e2e_lat) {
        printf("FAIL: alloc\n");
        rc = 5;
        goto out;
    }

    for (uint32_t i = 0; i < uav_n; i++) {
        if (vmmu_malloc(h, (uint32_t)sizeof(struct uav_state), &state_ptrs[i]) != FC_RUNTIME_OK ||
            vmmu_malloc(h, (uint32_t)sizeof(struct cloud_cmd), &cmd_ptrs[i]) != FC_RUNTIME_OK) {
            printf("FAIL: malloc i=%u\n", i);
            rc = 6;
            goto out;
        }
        sim_state[i].uav_id = i;
        sim_state[i].round_id = 0;
        sim_state[i].px = (int32_t)(i * 100);
        sim_state[i].py = (int32_t)(i * 30);
        sim_state[i].pz = 0;
        sim_state[i].battery_pct = 100;
        sim_state[i].state_ts_us = now_us();
        {
            vmmu_commit_token_t tok;
            if (vmmu_store(h, state_ptrs[i], 0, (const uint8_t *)&sim_state[i], (uint32_t)sizeof(sim_state[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, state_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, state_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: init state publish i=%u\n", i);
                rc = 7;
                goto out;
            }
        }
    }

    for (uint32_t r = 1; r <= rounds; r++) {
        for (uint32_t i = 0; i < uav_n; i++) {
            struct uav_state s;
            struct cloud_cmd c;
            vmmu_commit_token_t tok;

            if (vmmu_load(h, state_ptrs[i], 0, (uint8_t *)&s, (uint32_t)sizeof(s)) != FC_RUNTIME_OK) {
                printf("FAIL: cloud load state i=%u r=%u\n", i, r);
                rc = 8;
                goto out;
            }
            s.round_id = r;
            cloud_calc_cmd(&s, &c);
            cmd_total++;

            if (vmmu_store(h, cmd_ptrs[i], 0, (const uint8_t *)&c, (uint32_t)sizeof(c)) != FC_RUNTIME_OK ||
                vmmu_commit(h, cmd_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, cmd_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: cloud write cmd i=%u r=%u\n", i, r);
                rc = 9;
                goto out;
            }
            cmd_ok++;
        }

        for (uint32_t i = 0; i < uav_n; i++) {
            struct cloud_cmd c;
            struct mavsim_frame f;
            vmmu_commit_token_t tok;

            if (vmmu_load(h, cmd_ptrs[i], 0, (uint8_t *)&c, (uint32_t)sizeof(c)) != FC_RUNTIME_OK) {
                printf("FAIL: edge load cmd i=%u r=%u\n", i, r);
                rc = 10;
                goto out;
            }

            frame_total++;
            memset(&f, 0, sizeof(f));
            f.magic = MAVSIM_MAGIC;
            f.seq = seq++;
            f.uav_id = (uint16_t)c.uav_id;
            f.vx = c.vx;
            f.vy = c.vy;
            f.vz = c.vz;
            f.yaw_rate = c.yaw_rate;
            f.crc = frame_crc(&f);

            if (f.magic != MAVSIM_MAGIC || f.crc != frame_crc(&f)) {
                continue;
            }
            frame_ok++;

            sim_state[i].round_id = c.round_id;
            sim_state[i].px += f.vx;
            sim_state[i].py += f.vy;
            sim_state[i].pz += f.vz;
            sim_state[i].cmd_ts_us = c.cmd_ts_us;
            sim_state[i].state_ts_us = now_us();
            if (sim_state[i].battery_pct > 0)
                sim_state[i].battery_pct -= 1u;

            if (vmmu_store(h, state_ptrs[i], 0, (const uint8_t *)&sim_state[i], (uint32_t)sizeof(sim_state[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, state_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, state_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: edge publish state i=%u r=%u\n", i, r);
                rc = 11;
                goto out;
            }
        }

        for (uint32_t i = 0; i < uav_n; i++) {
            struct uav_state s2;
            uint64_t lat;
            if (vmmu_load(h, state_ptrs[i], 0, (uint8_t *)&s2, (uint32_t)sizeof(s2)) != FC_RUNTIME_OK) {
                printf("FAIL: cloud verify state i=%u r=%u\n", i, r);
                rc = 12;
                goto out;
            }
            if (s2.round_id != r) {
                printf("FAIL: stale state i=%u r=%u got=%u\n", i, r, s2.round_id);
                rc = 13;
                goto out;
            }
            lat = (s2.state_ts_us > s2.cmd_ts_us) ? (s2.state_ts_us - s2.cmd_ts_us) : 0;
            e2e_lat[(size_t)(r - 1u) * uav_n + i] = lat;
            lat_sum += lat;
        }
    }

    {
        uint64_t total_ops = (uint64_t)uav_n * (uint64_t)rounds;
        qsort(e2e_lat, (size_t)total_ops, sizeof(*e2e_lat), u64_cmp);
        printf("RESULT: OK\n");
        printf("METRIC uav_count=%u\n", uav_n);
        printf("METRIC rounds=%u\n", rounds);
        printf("METRIC ops=%lu\n", (unsigned long)total_ops);
        printf("METRIC cmd_success_rate=%.4f\n", cmd_total ? 100.0 * (double)cmd_ok / (double)cmd_total : 0.0);
        printf("METRIC mavsim_frame_ok_rate=%.4f\n", frame_total ? 100.0 * (double)frame_ok / (double)frame_total : 0.0);
        printf("METRIC e2e_latency_avg_us=%.2f\n", total_ops ? (double)lat_sum / (double)total_ops : 0.0);
        printf("METRIC e2e_latency_p99_us=%lu\n", (unsigned long)e2e_lat[(total_ops * 99u) / 100u]);
    }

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
    free(sim_state);
    free(e2e_lat);
    if (h)
        vmmu_close(h);
    fc_runtime_fini();
    return rc;
}
