#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_eal.h>
#include <rte_cycles.h>

#include "runtime.h"
#include "vmmu_api.h"

#define MSMP_MAX_UAV 128

struct uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    uint32_t proposed_cell;
    uint32_t battery_pct;
    uint64_t ts_us;
};

struct uav_decision {
    uint32_t uav_id;
    uint32_t round_id;
    uint32_t assigned_cell;
    uint32_t valid;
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

static uint32_t proposal_for(uint32_t uav_id, uint32_t round_id, uint32_t cell_count)
{
    uint32_t hot_cells = cell_count / 4u;
    if (hot_cells == 0)
        hot_cells = 1;
    return (uav_id + round_id * 3u) % hot_cells;
}

int main(int argc, char **argv)
{
    char *eal_argv[] = {
        "msmp-multi-uav-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", "1", "-n", "1"
    };
    uint8_t peer_ip[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0b};
    const uint32_t default_uav = 8;
    const uint32_t default_rounds = 200;
    const uint32_t default_cells = 32;
    uint32_t uav_n = default_uav;
    uint32_t rounds = default_rounds;
    uint32_t cells = default_cells;
    struct uav_state *states = NULL;
    struct uav_decision *decisions = NULL;
    uint64_t *loop_lat = NULL;
    uint32_t *freq = NULL;
    uint32_t *used = NULL;
    uint64_t total_lat = 0;
    uint64_t total_ops;
    uint64_t ok_decision = 0;
    uint64_t raw_conflict = 0;
    uint64_t final_conflict = 0;
    uint64_t begin_us;
    uint64_t end_us;
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t *state_ptrs = NULL;
    vmmu_ptr_t *decision_ptrs = NULL;
    int err = 0;

    if (argc > 1)
        uav_n = (uint32_t)strtoul(argv[1], NULL, 10);
    if (argc > 2)
        rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (argc > 3)
        cells = (uint32_t)strtoul(argv[3], NULL, 10);

    if (uav_n == 0 || uav_n > MSMP_MAX_UAV || rounds == 0 || cells == 0) {
        printf("usage: %s [uav_count<=128] [rounds] [cell_count]\n", argv[0]);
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

    h = vmmu_open(mock_exchange, NULL, peer_ip, 0x0bull, 1, 64, 1000);
    if (!h) {
        printf("FAIL: vmmu_open\n");
        fc_runtime_fini();
        return 4;
    }

    states = calloc(uav_n, sizeof(*states));
    decisions = calloc(uav_n, sizeof(*decisions));
    state_ptrs = calloc(uav_n, sizeof(*state_ptrs));
    decision_ptrs = calloc(uav_n, sizeof(*decision_ptrs));
    loop_lat = calloc((size_t)uav_n * (size_t)rounds, sizeof(*loop_lat));
    freq = calloc(cells, sizeof(*freq));
    used = calloc(cells, sizeof(*used));
    if (!states || !decisions || !state_ptrs || !decision_ptrs || !loop_lat || !freq || !used) {
        printf("FAIL: alloc\n");
        err = 5;
        goto out;
    }

    for (uint32_t i = 0; i < uav_n; i++) {
        if (vmmu_malloc(h, (uint32_t)sizeof(struct uav_state), &state_ptrs[i]) != FC_RUNTIME_OK) {
            printf("FAIL: vmmu_malloc state i=%u\n", i);
            err = 6;
            goto out;
        }
        if (vmmu_malloc(h, (uint32_t)sizeof(struct uav_decision), &decision_ptrs[i]) != FC_RUNTIME_OK) {
            printf("FAIL: vmmu_malloc decision i=%u\n", i);
            err = 7;
            goto out;
        }
    }

    begin_us = now_us();
    for (uint32_t r = 0; r < rounds; r++) {
        memset(freq, 0, cells * sizeof(*freq));
        memset(used, 0, cells * sizeof(*used));

        for (uint32_t i = 0; i < uav_n; i++) {
            vmmu_commit_token_t tok;
            uint64_t t0 = now_us();
            states[i].uav_id = i;
            states[i].round_id = r;
            states[i].proposed_cell = proposal_for(i, r, cells);
            states[i].battery_pct = 50u + ((i * 13u + r * 7u) % 50u);
            states[i].ts_us = t0;
            freq[states[i].proposed_cell]++;

            if (vmmu_store(h, state_ptrs[i], 0, (const uint8_t *)&states[i], (uint32_t)sizeof(states[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, state_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, state_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: state write i=%u round=%u\n", i, r);
                err = 8;
                goto out;
            }
            loop_lat[(size_t)r * uav_n + i] = t0;
        }

        for (uint32_t c = 0; c < cells; c++)
            if (freq[c] > 1)
                raw_conflict += (uint64_t)(freq[c] - 1u);

        for (uint32_t i = 0; i < uav_n; i++) {
            vmmu_commit_token_t tok;
            uint32_t pref = states[i].proposed_cell % cells;
            uint32_t assign = pref;
            uint32_t scanned = 0;
            while (used[assign] && scanned < cells) {
                assign = (assign + 1u) % cells;
                scanned++;
            }
            if (used[assign]) {
                decisions[i].valid = 0;
                decisions[i].assigned_cell = pref;
            } else {
                used[assign] = 1;
                decisions[i].valid = 1;
                decisions[i].assigned_cell = assign;
            }
            decisions[i].uav_id = i;
            decisions[i].round_id = r;

            if (vmmu_store(h, decision_ptrs[i], 0, (const uint8_t *)&decisions[i], (uint32_t)sizeof(decisions[i])) != FC_RUNTIME_OK ||
                vmmu_commit(h, decision_ptrs[i], &tok) != FC_RUNTIME_OK ||
                vmmu_wait(h, decision_ptrs[i], &tok, 2000) != 0) {
                printf("FAIL: decision write i=%u round=%u\n", i, r);
                err = 9;
                goto out;
            }
        }

        memset(freq, 0, cells * sizeof(*freq));
        for (uint32_t i = 0; i < uav_n; i++) {
            struct uav_decision d;
            uint64_t t1 = now_us();
            if (vmmu_load(h, decision_ptrs[i], 0, (uint8_t *)&d, (uint32_t)sizeof(d)) != FC_RUNTIME_OK) {
                printf("FAIL: decision read i=%u round=%u\n", i, r);
                err = 10;
                goto out;
            }
            if (d.valid && d.uav_id == i && d.round_id == r)
                ok_decision++;
            if (d.valid)
                freq[d.assigned_cell % cells]++;

            loop_lat[(size_t)r * uav_n + i] = t1 - loop_lat[(size_t)r * uav_n + i];
            total_lat += loop_lat[(size_t)r * uav_n + i];
        }
        for (uint32_t c = 0; c < cells; c++)
            if (freq[c] > 1)
                final_conflict += (uint64_t)(freq[c] - 1u);
    }
    end_us = now_us();

    total_ops = (uint64_t)uav_n * (uint64_t)rounds;
    qsort(loop_lat, (size_t)total_ops, sizeof(uint64_t), u64_cmp);
    printf("RESULT: OK\n");
    printf("METRIC uav_count=%u\n", uav_n);
    printf("METRIC rounds=%u\n", rounds);
    printf("METRIC cell_count=%u\n", cells);
    printf("METRIC total_ops=%lu\n", (unsigned long)total_ops);
    printf("METRIC decision_success_rate=%.4f\n", total_ops ? (100.0 * (double)ok_decision / (double)total_ops) : 0.0);
    printf("METRIC raw_conflict_rate=%.6f\n", total_ops ? ((double)raw_conflict / (double)total_ops) : 0.0);
    printf("METRIC final_conflict_rate=%.6f\n", total_ops ? ((double)final_conflict / (double)total_ops) : 0.0);
    printf("METRIC avg_loop_us=%.2f\n", total_ops ? ((double)total_lat / (double)total_ops) : 0.0);
    printf("METRIC p99_loop_us=%lu\n", (unsigned long)loop_lat[(total_ops * 99u) / 100u]);
    printf("METRIC throughput_ops_per_sec=%.2f\n",
           (end_us > begin_us) ? ((double)total_ops * 1000000.0 / (double)(end_us - begin_us)) : 0.0);

out:
    if (state_ptrs && decision_ptrs && h) {
        for (uint32_t i = 0; i < uav_n; i++) {
            if (state_ptrs[i].hi || state_ptrs[i].lo)
                (void)vmmu_free(h, state_ptrs[i]);
            if (decision_ptrs[i].hi || decision_ptrs[i].lo)
                (void)vmmu_free(h, decision_ptrs[i]);
        }
    }
    free(states);
    free(decisions);
    free(state_ptrs);
    free(decision_ptrs);
    free(loop_lat);
    free(freq);
    free(used);
    if (h)
        vmmu_close(h);
    fc_runtime_fini();
    return err;
}
