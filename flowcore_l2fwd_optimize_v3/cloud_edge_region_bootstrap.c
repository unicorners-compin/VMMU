#include <arpa/inet.h>
#include <netinet/in.h>
#include <rte_eal.h>
#include <rte_ether.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "runtime.h"
#include "runtime_client.h"
#include "runtime_dpdk_transport.h"

#define MAX_UAV 512u
#define FC_EAL_ARGV_MAX 64

static int parse_u16_env(const char *name, uint16_t *out, uint16_t defval)
{
    const char *v = getenv(name);
    char *end = NULL;
    unsigned long n;
    if (!out) {
        return -1;
    }
    if (!v || v[0] == '\0') {
        *out = defval;
        return 0;
    }
    n = strtoul(v, &end, 0);
    if (!end || *end != '\0' || n > 0xffffu) {
        return -1;
    }
    *out = (uint16_t)n;
    return 0;
}

static int parse_mac_env(const char *name, struct rte_ether_addr *out)
{
    const char *v = getenv(name);
    if (!v || v[0] == '\0' || !out) {
        return -1;
    }
    return rte_ether_unformat_addr(v, out);
}

static int build_eal_argv(char **base,
                          int base_argc,
                          const char *extra,
                          char **out_argv,
                          int out_max,
                          char **extra_buf_out)
{
    int argc = 0;
    char *tok;
    char *save = NULL;
    char *dup = NULL;

    if (!base || !out_argv || out_max <= 0) {
        return -1;
    }
    for (int i = 0; i < base_argc && argc < out_max; i++) {
        out_argv[argc++] = base[i];
    }
    if (!extra || extra[0] == '\0') {
        if (extra_buf_out) {
            *extra_buf_out = NULL;
        }
        return argc;
    }
    dup = strdup(extra);
    if (!dup) {
        return -1;
    }
    tok = strtok_r(dup, " \t", &save);
    while (tok) {
        if (argc >= out_max) {
            free(dup);
            return -1;
        }
        out_argv[argc++] = tok;
        tok = strtok_r(NULL, " \t", &save);
    }
    if (extra_buf_out) {
        *extra_buf_out = dup;
    } else {
        free(dup);
    }
    return argc;
}

static int setup_dpdk_port(uint16_t port_id, uint16_t rxq, uint16_t txq, struct rte_mempool *mp)
{
    struct rte_eth_conf conf;
    uint16_t nports;
    int err;

    nports = rte_eth_dev_count_avail();
    if (port_id >= nports) {
        return -1;
    }

    memset(&conf, 0, sizeof(conf));
    err = rte_eth_dev_configure(port_id, (uint16_t)(rxq + 1u), (uint16_t)(txq + 1u), &conf);
    if (err < 0) {
        return err;
    }
    err = rte_eth_rx_queue_setup(port_id, rxq, 1024, rte_eth_dev_socket_id(port_id), NULL, mp);
    if (err < 0) {
        return err;
    }
    err = rte_eth_tx_queue_setup(port_id, txq, 1024, rte_eth_dev_socket_id(port_id), NULL);
    if (err < 0) {
        return err;
    }
    err = rte_eth_dev_start(port_id);
    if (err < 0) {
        return err;
    }
    rte_eth_promiscuous_enable(port_id);
    return 0;
}

static void make_peer_ip(uint32_t idx, uint8_t out[16])
{
    memset(out, 0, 16);
    out[0] = 0xfc;
    out[15] = (uint8_t)(0x20u + (idx % 200u));
}

static void ip_hex(const uint8_t ip[16], char out[33])
{
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = hex[(ip[i] >> 4) & 0xf];
        out[i * 2 + 1] = hex[ip[i] & 0xf];
    }
    out[32] = 0;
}

static int remote_malloc_with_replay_retry(struct fc_runtime_client *client,
                                           const uint8_t peer_ip[16],
                                           uint32_t bytes,
                                           uint16_t ack_window,
                                           struct fc_runtime_remote_mem *out)
{
    int rc = FC_RUNTIME_EUNSUPPORTED;
    for (int i = 0; i < 6; i++) {
        rc = fc_runtime_client_remote_malloc(client, peer_ip, bytes, ack_window, out);
        if (rc == FC_RUNTIME_OK) {
            return rc;
        }
        if (rc != FC_RUNTIME_EREPLAY && rc != FC_RUNTIME_ELATE_REPLAY) {
            return rc;
        }
        usleep(1000);
    }
    return rc;
}

int main(int argc, char **argv)
{
    const char *transport = getenv("CLOUD_EDGE_TRANSPORT");
    int use_dpdk = transport && strcmp(transport, "dpdk") == 0;
    const char *edge_ip = "10.77.0.11";
    uint16_t edge_port = 39090;
    uint32_t uav_n = 8;
    const char *map_path = "/home/zyren/VMMU/tmp/cloud_edge_map.csv";
    uint16_t session_id = 1;

    struct fc_runtime_dpdk_transport dpdk;
    struct fc_runtime_dpdk_transport_cfg dpdk_cfg;
    struct rte_mempool *dpdk_mp = NULL;
    struct rte_ether_addr dst_mac;
    struct rte_ether_addr src_mac;
    struct fc_runtime_client client;
    FILE *fp = NULL;
    int rc = 0;

    if (argc > 1) {
        edge_ip = argv[1];
    }
    if (argc > 2) {
        edge_port = (uint16_t)strtoul(argv[2], NULL, 10);
    }
    if (argc > 3) {
        uav_n = (uint32_t)strtoul(argv[3], NULL, 10);
    }
    if (argc > 4) {
        map_path = argv[4];
    }
    if (argc > 5) {
        session_id = (uint16_t)strtoul(argv[5], NULL, 10);
    }
    if (uav_n == 0 || uav_n > MAX_UAV) {
        printf("usage: %s [edge_ip] [edge_port] [uav_count<=512] [map_path] [session_id]\n", argv[0]);
        return 1;
    }

    if (!use_dpdk) {
        printf("FAIL: CLOUD_EDGE_TRANSPORT must be dpdk\n");
        return 2;
    }
    {
        uint16_t port = 0, rxq = 0, txq = 0;
        char lcore_arg[16];
        char *lcore_env;
        char *base_argv[] = {"cloud-edge-bootstrap", "--no-huge", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
        char *argv_buf[FC_EAL_ARGV_MAX];
        char *extra_dup = NULL;
        const char *extra = getenv("VMMU_DPDK_EAL_ARGS");
        int eal_argc;

        if (parse_u16_env("VMMU_DPDK_PORT", &port, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_RXQ", &rxq, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_TXQ", &txq, 0) != 0) {
            printf("FAIL: invalid VMMU_DPDK_PORT/RXQ/TXQ\n");
            return 2;
        }
        if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
            printf("FAIL: VMMU_DPDK_DST_MAC is required in dpdk mode\n");
            return 3;
        }

        lcore_env = getenv("BENCH_LCORE");
        if (lcore_env && lcore_env[0] != '\0') {
            snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
        } else {
            snprintf(lcore_arg, sizeof(lcore_arg), "1");
        }
        eal_argc = build_eal_argv(base_argv,
                                  (int)(sizeof(base_argv) / sizeof(base_argv[0])),
                                  extra,
                                  argv_buf,
                                  FC_EAL_ARGV_MAX,
                                  &extra_dup);
        if (eal_argc < 0 || rte_eal_init(eal_argc, argv_buf) < 0) {
            free(extra_dup);
            printf("FAIL: rte_eal_init\n");
            return 4;
        }
        free(extra_dup);

        dpdk_mp = rte_pktmbuf_pool_create(
            "cloud_edge_bootstrap_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
        if (!dpdk_mp) {
            printf("FAIL: rte_pktmbuf_pool_create\n");
            return 5;
        }
        rc = setup_dpdk_port(port, rxq, txq, dpdk_mp);
        if (rc < 0) {
            printf("FAIL: setup_dpdk_port rc=%d\n", rc);
            return 6;
        }
        rte_eth_macaddr_get(port, &src_mac);
        memset(&dpdk_cfg, 0, sizeof(dpdk_cfg));
        dpdk_cfg.port_id = port;
        dpdk_cfg.rx_queue_id = rxq;
        dpdk_cfg.tx_queue_id = txq;
        dpdk_cfg.mbuf_pool = dpdk_mp;
        dpdk_cfg.src_mac = src_mac;
        dpdk_cfg.dst_mac = dst_mac;
        rc = fc_runtime_dpdk_transport_init(&dpdk, &dpdk_cfg);
        if (rc != 0) {
            printf("FAIL: fc_runtime_dpdk_transport_init\n");
            return 7;
        }
        rc = fc_runtime_client_init_dpdk(&client, &dpdk, 1000);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: fc_runtime_client_init_dpdk rc=%d\n", rc);
            return 8;
        }
    }
    fp = fopen(map_path, "w");
    if (!fp) {
        perror("fopen map_path");
        return 6;
    }
    fprintf(fp, "#uav_id,peer_ip_hex,session_id,state_vaddr,state_size,state_region_id,state_generation,state_total_chunks,state_ack_window,cmd_vaddr,cmd_size,cmd_region_id,cmd_generation,cmd_total_chunks,cmd_ack_window\n");

    for (uint32_t i = 0; i < uav_n; i++) {
        uint8_t peer_ip[16];
        char ip32[33];
        struct fc_runtime_remote_mem state_mem;
        struct fc_runtime_remote_mem cmd_mem;
        uint16_t uav_session = (uint16_t)(session_id + (uint16_t)i);
        if (uav_session == 0)
            uav_session = 1;

        rc = fc_runtime_client_set_session(&client, uav_session);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: fc_runtime_client_set_session uav=%u rc=%d\n", i, rc);
            fclose(fp);
            return 5;
        }

        make_peer_ip(i, peer_ip);
        ip_hex(peer_ip, ip32);

        rc = remote_malloc_with_replay_retry(&client, peer_ip, 64u, 64, &state_mem);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: malloc state uav=%u rc=%d\n", i, rc);
            fclose(fp);
            return 7;
        }
        rc = remote_malloc_with_replay_retry(&client, peer_ip, 64u, 64, &cmd_mem);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: malloc cmd uav=%u rc=%d\n", i, rc);
            fclose(fp);
            return 8;
        }

        fprintf(fp,
                "%u,%s,%u,%llu,%u,%u,%u,%u,%u,%llu,%u,%u,%u,%u,%u\n",
                i,
                ip32,
                (unsigned)uav_session,
                (unsigned long long)state_mem.vaddr,
                (unsigned)state_mem.size,
                (unsigned)state_mem.region_id,
                (unsigned)state_mem.generation,
                (unsigned)state_mem.total_chunks,
                (unsigned)state_mem.ack_window,
                (unsigned long long)cmd_mem.vaddr,
                (unsigned)cmd_mem.size,
                (unsigned)cmd_mem.region_id,
                (unsigned)cmd_mem.generation,
                (unsigned)cmd_mem.total_chunks,
                (unsigned)cmd_mem.ack_window);
    }

    fclose(fp);

    printf("RESULT: OK\n");
    printf("METRIC transport=dpdk\n");
    printf("METRIC map_path=%s\n", map_path);
    printf("METRIC uav_count=%u\n", uav_n);
    printf("METRIC edge_ip=%s\n", edge_ip);
    printf("METRIC edge_port=%u\n", (unsigned)edge_port);
    return 0;
}
