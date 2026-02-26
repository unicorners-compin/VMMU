#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <rte_eal.h>

#include "runtime.h"
#include "runtime_client.h"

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

    if (tx_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;
    memcpy(tmp, tx_payload, FC_RUNTIME_PAYLOAD_LEN);
    if (!fc_runtime_is_packet(tmp, FC_RUNTIME_PAYLOAD_LEN))
        return -2;

    should_reply = fc_runtime_handle(tmp, FC_RUNTIME_PAYLOAD_LEN);
    if (should_reply) {
        memcpy(rx_payload, tmp, FC_RUNTIME_PAYLOAD_LEN);
        *rx_len = FC_RUNTIME_PAYLOAD_LEN;
    } else {
        *rx_len = 0;
    }
    return 0;
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    struct fc_runtime_client c;
    struct fc_runtime_remote_mem m;
    uint8_t peer_ip[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0b};
    uint8_t *src = NULL;
    uint32_t payload_bytes = 256u * 1024u * 1024u;
    int rounds = 5;
    int i;
    int err;
    double begin;
    double end;
    double total_sec = 0.0;
    uint64_t total_bytes = 0;
    uint64_t total_pkts = 0;
    char lcore_arg[16];
    char *lcore_env;
    char *eal_argv[] = {"rt-bench", "--no-huge", "--no-pci", "--no-shconf", "-l", lcore_arg, "-n", "1"};

    if (argc > 1) {
        payload_bytes = (uint32_t)strtoul(argv[1], NULL, 10);
    }
    if (argc > 2) {
        rounds = atoi(argv[2]);
    }
    if (payload_bytes == 0 || rounds <= 0) {
        printf("usage: %s [payload_bytes] [rounds]\n", argv[0]);
        return 1;
    }

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0') {
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    } else {
        snprintf(lcore_arg, sizeof(lcore_arg), "70");
    }

    if (rte_eal_init((int)(sizeof(eal_argv) / sizeof(eal_argv[0])), eal_argv) < 0) {
        printf("FAIL: eal init\n");
        return 2;
    }

    src = (uint8_t *)malloc(payload_bytes);
    if (!src) {
        printf("FAIL: malloc src\n");
        return 3;
    }
    for (i = 0; i < (int)payload_bytes; i++)
        src[i] = (uint8_t)(i & 0xff);

    if (fc_runtime_init((size_t)payload_bytes * 2u + 16u * 1024u * 1024u, 0) != 0) {
        printf("FAIL: runtime init\n");
        free(src);
        return 4;
    }

    err = fc_runtime_client_init(&c, mock_exchange, NULL, 1000);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: client init %d\n", err);
        free(src);
        return 5;
    }

    err = fc_runtime_client_remote_malloc(&c, peer_ip, payload_bytes, 64, &m);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: remote malloc %d\n", err);
        free(src);
        return 6;
    }

    for (i = 0; i < rounds; i++) {
        begin = now_sec();
        err = fc_runtime_client_write(&c, &m, src, payload_bytes);
        end = now_sec();
        if (err != FC_RUNTIME_OK) {
            printf("FAIL: write round=%d err=%d\n", i, err);
            fc_runtime_client_free(&c, &m);
            fc_runtime_fini();
            free(src);
            return 7;
        }
        total_sec += (end - begin);
        total_bytes += payload_bytes;
        total_pkts += ((uint64_t)payload_bytes + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX;
    }

    err = fc_runtime_client_free(&c, &m);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: free %d\n", err);
        fc_runtime_fini();
        free(src);
        return 8;
    }

    printf("payload_bytes=%u rounds=%d total_bytes=%" PRIu64 " total_sec=%.6f\n",
           payload_bytes, rounds, total_bytes, total_sec);
    printf("throughput=%.3f Gbps packet_rate=%.3f Mpps\n",
           (double)total_bytes * 8.0 / total_sec / 1e9,
           (double)total_pkts / total_sec / 1e6);

    fc_runtime_fini();
    free(src);
    return 0;
}
