#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_eal.h>

#include "runtime.h"
#include "vmmu_api.h"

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

    if (!tx_payload || !rx_payload || !rx_len)
        return -1;
    if (tx_len != FC_RUNTIME_PAYLOAD_LEN)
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

int main(int argc, char **argv)
{
    char lcore_arg[16];
    char *lcore_env;
    char *eal_argv[] = {"vmmu-api-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
    uint8_t peer_ip[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0b};
    size_t heap_candidates[] = {
        64ULL * 1024ULL * 1024ULL,
        16ULL * 1024ULL * 1024ULL,
        4ULL * 1024ULL * 1024ULL,
        1ULL * 1024ULL * 1024ULL
    };
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t ptr;
    vmmu_commit_token_t tok;
    uint8_t *src = NULL;
    uint8_t *dst = NULL;
    uint32_t bytes = 4096;
    int err;

    if (argc > 1)
        bytes = (uint32_t)strtoul(argv[1], NULL, 10);
    if (bytes == 0) {
        printf("usage: %s [bytes]\n", argv[0]);
        return 1;
    }

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0')
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    else
        snprintf(lcore_arg, sizeof(lcore_arg), "1");

    setenv("XDG_RUNTIME_DIR", "/tmp", 1);

    if (rte_eal_init((int)(sizeof(eal_argv) / sizeof(eal_argv[0])), eal_argv) < 0) {
        printf("FAIL: rte_eal_init\n");
        return 2;
    }
    {
        uint32_t i;
        int inited = 0;
        for (i = 0; i < sizeof(heap_candidates) / sizeof(heap_candidates[0]); i++) {
            if (fc_runtime_init(heap_candidates[i], 0) == 0) {
                inited = 1;
                break;
            }
        }
        if (!inited) {
            printf("FAIL: fc_runtime_init\n");
            return 3;
        }
    }

    src = (uint8_t *)malloc(bytes);
    dst = (uint8_t *)malloc(bytes);
    if (!src || !dst) {
        printf("FAIL: malloc buffers\n");
        err = 4;
        goto out;
    }
    for (uint32_t i = 0; i < bytes; i++)
        src[i] = (uint8_t)(i & 0xffu);
    memset(dst, 0, bytes);

    h = vmmu_open(mock_exchange, NULL, peer_ip, 0x0bull, 1, 64, 1000);
    if (!h) {
        printf("FAIL: vmmu_open\n");
        err = 5;
        goto out;
    }

    err = vmmu_malloc(h, bytes, &ptr);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_malloc err=%d\n", err);
        goto out;
    }

    err = vmmu_store(h, ptr, 0, src, bytes);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_store err=%d\n", err);
        goto out;
    }

    err = vmmu_commit(h, ptr, &tok);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_commit err=%d\n", err);
        goto out;
    }

    err = vmmu_wait(h, ptr, &tok, 2000);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_wait err=%d (%s)\n", err, err == -ETIMEDOUT ? "timeout" : "runtime");
        goto out;
    }

    err = vmmu_load(h, ptr, 0, dst, bytes);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_load err=%d\n", err);
        goto out;
    }

    if (memcmp(src, dst, bytes) != 0) {
        printf("FAIL: verify mismatch\n");
        err = 6;
        goto out;
    }

    err = vmmu_free(h, ptr);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_free err=%d\n", err);
        goto out;
    }

    printf("PASS: bytes=%u epoch=%u\n", bytes, tok.epoch_id);
    err = 0;

out:
    if (h)
        vmmu_close(h);
    free(src);
    free(dst);
    fc_runtime_fini();
    return err;
}
