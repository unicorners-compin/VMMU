#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_eal.h>

#include "runtime.h"
#include "vmmu_api.h"

typedef struct handover_lease {
    uint32_t active_writer_id;
    uint32_t lease_epoch;
    uint32_t lease_valid;
    uint32_t reserved;
} handover_lease_t;

typedef struct handover_cmd {
    uint32_t writer_id;
    uint32_t lease_epoch;
    uint32_t cmd_seq;
    uint32_t reserved;
    double target_lat;
    double target_lon;
    double target_alt;
} handover_cmd_t;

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

static int init_local_runtime(void)
{
    char *argv[] = {"multi-bs-handover-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", "1", "-n", "1"};
    int argc = (int)(sizeof(argv) / sizeof(argv[0]));

    if (rte_eal_init(argc, argv) < 0)
        return -1;
    if (fc_runtime_init(64ull * 1024ull * 1024ull, 0) != 0)
        return -1;
    return 0;
}

static int load_lease(vmmu_handle_t *h, vmmu_ptr_t ptr, handover_lease_t *out)
{
    return vmmu_load(h, ptr, 0, (uint8_t *)out, (uint32_t)sizeof(*out));
}

static int store_lease(vmmu_handle_t *h, vmmu_ptr_t ptr, const handover_lease_t *in)
{
    vmmu_commit_token_t tok;
    int rc = vmmu_store(h, ptr, 0, (const uint8_t *)in, (uint32_t)sizeof(*in));
    if (rc != FC_RUNTIME_OK)
        return rc;
    rc = vmmu_commit(h, ptr, &tok);
    if (rc != FC_RUNTIME_OK)
        return rc;
    return vmmu_wait(h, ptr, &tok, 1000);
}

static int load_cmd(vmmu_handle_t *h, vmmu_ptr_t ptr, handover_cmd_t *out)
{
    return vmmu_load(h, ptr, 0, (uint8_t *)out, (uint32_t)sizeof(*out));
}

static int store_cmd(vmmu_handle_t *h, vmmu_ptr_t ptr, const handover_cmd_t *in)
{
    vmmu_commit_token_t tok;
    int rc = vmmu_store(h, ptr, 0, (const uint8_t *)in, (uint32_t)sizeof(*in));
    if (rc != FC_RUNTIME_OK)
        return rc;
    rc = vmmu_commit(h, ptr, &tok);
    if (rc != FC_RUNTIME_OK)
        return rc;
    return vmmu_wait(h, ptr, &tok, 1000);
}

static int writer_try_write(vmmu_handle_t *h,
                            vmmu_ptr_t lease_ptr,
                            vmmu_ptr_t cmd_ptr,
                            uint32_t writer_id,
                            uint32_t cmd_seq,
                            double lat,
                            double lon,
                            double alt)
{
    handover_lease_t lease;
    handover_cmd_t cmd;
    int rc;

    rc = load_lease(h, lease_ptr, &lease);
    if (rc != FC_RUNTIME_OK)
        return rc;
    if (!lease.lease_valid || lease.active_writer_id != writer_id)
        return FC_RUNTIME_EREPLAY;

    rc = load_cmd(h, cmd_ptr, &cmd);
    if (rc != FC_RUNTIME_OK)
        return rc;
    if (cmd.lease_epoch > lease.lease_epoch)
        return FC_RUNTIME_ELATE_REPLAY;
    if (cmd.lease_epoch == lease.lease_epoch && cmd_seq <= cmd.cmd_seq)
        return FC_RUNTIME_EREPLAY;

    memset(&cmd, 0, sizeof(cmd));
    cmd.writer_id = writer_id;
    cmd.lease_epoch = lease.lease_epoch;
    cmd.cmd_seq = cmd_seq;
    cmd.target_lat = lat;
    cmd.target_lon = lon;
    cmd.target_alt = alt;
    return store_cmd(h, cmd_ptr, &cmd);
}

int main(void)
{
    uint8_t peer_ip[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x21};
    vmmu_handle_t *h = NULL;
    vmmu_ptr_t lease_ptr = {0}, cmd_ptr = {0};
    handover_lease_t lease;
    handover_cmd_t cmd;
    int rc;
    int reject_before_handover = 0;
    int reject_after_handover = 0;

    if (init_local_runtime() != 0) {
        printf("FAIL: init_local_runtime\n");
        return 1;
    }

    h = vmmu_open(mock_exchange, NULL, peer_ip, 0x2001ull, 1, 32, 1000);
    if (!h) {
        printf("FAIL: vmmu_open\n");
        fc_runtime_fini();
        return 2;
    }

    rc = vmmu_malloc(h, (uint32_t)sizeof(handover_lease_t), &lease_ptr);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_malloc lease rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 3;
    }
    rc = vmmu_malloc(h, (uint32_t)sizeof(handover_cmd_t), &cmd_ptr);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_malloc cmd rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 4;
    }

    memset(&lease, 0, sizeof(lease));
    lease.active_writer_id = 1;
    lease.lease_epoch = 1;
    lease.lease_valid = 1;
    rc = store_lease(h, lease_ptr, &lease);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: init lease rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 5;
    }

    rc = writer_try_write(h, lease_ptr, cmd_ptr, 1, 1, 39.90, 116.40, 100.0);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: writer1 initial write rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 6;
    }

    rc = writer_try_write(h, lease_ptr, cmd_ptr, 2, 1, 39.91, 116.41, 110.0);
    if (rc == FC_RUNTIME_OK) {
        printf("FAIL: writer2 should be rejected before handover\n");
        vmmu_close(h);
        fc_runtime_fini();
        return 7;
    }
    reject_before_handover++;

    lease.active_writer_id = 2;
    lease.lease_epoch = 2;
    lease.lease_valid = 1;
    rc = store_lease(h, lease_ptr, &lease);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: handover lease update rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 8;
    }

    rc = writer_try_write(h, lease_ptr, cmd_ptr, 1, 2, 39.92, 116.42, 120.0);
    if (rc == FC_RUNTIME_OK) {
        printf("FAIL: writer1 should be rejected after handover\n");
        vmmu_close(h);
        fc_runtime_fini();
        return 9;
    }
    reject_after_handover++;

    rc = writer_try_write(h, lease_ptr, cmd_ptr, 2, 1, 39.93, 116.43, 130.0);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: writer2 write after handover rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 10;
    }

    rc = load_cmd(h, cmd_ptr, &cmd);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: load final cmd rc=%d\n", rc);
        vmmu_close(h);
        fc_runtime_fini();
        return 11;
    }
    if (cmd.writer_id != 2 || cmd.lease_epoch != 2 || cmd.cmd_seq != 1) {
        printf("FAIL: final cmd mismatch writer=%u epoch=%u seq=%u\n",
               cmd.writer_id, cmd.lease_epoch, cmd.cmd_seq);
        vmmu_close(h);
        fc_runtime_fini();
        return 12;
    }

    printf("METRIC reject_before_handover=%d\n", reject_before_handover);
    printf("METRIC reject_after_handover=%d\n", reject_after_handover);
    printf("METRIC final_writer=%u final_epoch=%u final_seq=%u\n",
           cmd.writer_id, cmd.lease_epoch, cmd.cmd_seq);
    printf("PASS: multi_bs_handover\n");

    vmmu_close(h);
    fc_runtime_fini();
    return 0;
}
