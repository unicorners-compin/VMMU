#include <inttypes.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_byteorder.h>
#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>

#include "runtime.h"
#include "runtime_dpdk_transport.h"

static volatile sig_atomic_t g_stop = 0;

#define FC_EAL_ARGV_MAX 64

static int obs_enabled(void)
{
    static int inited = 0;
    static int enabled = 0;
    if (!inited) {
        const char *v = getenv("FC_RUNTIME_DPDK_OBS");
        enabled = (v && v[0] != '\0') ? 1 : 0;
        inited = 1;
    }
    return enabled;
}

static void on_sigint(int signo)
{
    (void)signo;
    g_stop = 1;
}

static int parse_u16_env(const char *name, uint16_t *out, uint16_t defval)
{
    const char *v = getenv(name);
    char *end = NULL;
    unsigned long n;
    if (!out)
        return -1;
    if (!v || v[0] == '\0') {
        *out = defval;
        return 0;
    }
    n = strtoul(v, &end, 0);
    if (!end || *end != '\0' || n > 0xffffu)
        return -1;
    *out = (uint16_t)n;
    return 0;
}

static int parse_mac_env(const char *name, struct rte_ether_addr *out)
{
    const char *v = getenv(name);
    if (!v || v[0] == '\0' || !out)
        return -1;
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

    if (!base || !out_argv || out_max <= 0)
        return -1;
    for (int i = 0; i < base_argc && argc < out_max; i++)
        out_argv[argc++] = base[i];
    if (!extra || extra[0] == '\0') {
        if (extra_buf_out)
            *extra_buf_out = NULL;
        return argc;
    }
    dup = strdup(extra);
    if (!dup)
        return -1;
    tok = strtok_r(dup, " \t", &save);
    while (tok) {
        if (argc >= out_max) {
            free(dup);
            return -1;
        }
        out_argv[argc++] = tok;
        tok = strtok_r(NULL, " \t", &save);
    }
    if (extra_buf_out)
        *extra_buf_out = dup;
    else
        free(dup);
    return argc;
}

static int setup_port(uint16_t port_id, uint16_t rxq, uint16_t txq, struct rte_mempool *mp)
{
    struct rte_eth_conf conf;
    uint16_t nports;
    int err;

    nports = rte_eth_dev_count_avail();
    if (port_id >= nports)
        return -1;

    memset(&conf, 0, sizeof(conf));
    err = rte_eth_dev_configure(port_id, (uint16_t)(rxq + 1u), (uint16_t)(txq + 1u), &conf);
    if (err < 0)
        return err;
    err = rte_eth_rx_queue_setup(port_id, rxq, 1024, rte_eth_dev_socket_id(port_id), NULL, mp);
    if (err < 0)
        return err;
    err = rte_eth_tx_queue_setup(port_id, txq, 1024, rte_eth_dev_socket_id(port_id), NULL);
    if (err < 0)
        return err;
    err = rte_eth_dev_start(port_id);
    if (err < 0)
        return err;
    rte_eth_promiscuous_enable(port_id);
    return 0;
}

int main(int argc, char **argv)
{
    char lcore_arg[16];
    char *lcore_env;
    char *eal_argv[] = {"runtime-dpdk-server", "--no-huge", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
    char *eal_argv_buf[FC_EAL_ARGV_MAX];
    char *eal_extra_dup = NULL;
    const char *eal_extra = getenv("VMMU_DPDK_EAL_ARGS");
    int eal_argc = 0;
    uint16_t port = 0;
    uint16_t rxq = 0;
    uint16_t txq = 0;
    uint16_t ether_type = FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE;
    size_t heap_bytes = 64ULL * 1024ULL * 1024ULL;
    struct rte_mempool *mp = NULL;
    struct rte_ether_addr dst_mac;
    struct rte_mbuf *pkts[32];
    uint64_t rx_ok = 0, tx_ok = 0, rx_drop = 0;
    uint64_t rx_short_eth = 0, rx_etype_mismatch = 0, rx_len_mismatch = 0, rx_non_runtime = 0;
    uint64_t tx_drop = 0;
    int err;

    (void)argc;
    (void)argv;

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0')
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    else
        snprintf(lcore_arg, sizeof(lcore_arg), "1");

    if (parse_u16_env("VMMU_DPDK_PORT", &port, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_RXQ", &rxq, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_TXQ", &txq, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_ETHER_TYPE", &ether_type, FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE) != 0) {
        printf("FAIL: invalid VMMU_DPDK_* env\n");
        return 1;
    }
    if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
        printf("FAIL: VMMU_DPDK_DST_MAC is required\n");
        return 2;
    }

    eal_argc = build_eal_argv(eal_argv,
                              (int)(sizeof(eal_argv) / sizeof(eal_argv[0])),
                              eal_extra,
                              eal_argv_buf,
                              FC_EAL_ARGV_MAX,
                              &eal_extra_dup);
    if (eal_argc < 0) {
        printf("FAIL: invalid VMMU_DPDK_EAL_ARGS\n");
        return 3;
    }
    if (rte_eal_init(eal_argc, eal_argv_buf) < 0) {
        printf("FAIL: rte_eal_init\n");
        free(eal_extra_dup);
        return 3;
    }

    mp = rte_pktmbuf_pool_create("runtime_dpdk_server_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
    if (!mp) {
        printf("FAIL: rte_pktmbuf_pool_create\n");
        return 4;
    }

    err = setup_port(port, rxq, txq, mp);
    if (err < 0) {
        printf("FAIL: setup_port err=%d\n", err);
        return 5;
    }

    if (fc_runtime_init(heap_bytes, 0) != 0) {
        printf("FAIL: fc_runtime_init\n");
        return 6;
    }

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    printf("runtime_dpdk_server start port=%u rxq=%u txq=%u ether=0x%04x\n",
           port, rxq, txq, ether_type);

    while (!g_stop) {
        uint16_t n = rte_eth_rx_burst(port, rxq, pkts, RTE_DIM(pkts));
        if (n == 0)
            continue;
        for (uint16_t i = 0; i < n; i++) {
            struct rte_mbuf *m = pkts[i];
            struct rte_ether_hdr *eth;
            uint8_t *data;
            uint16_t plen;
            int should_reply;

            if (rte_pktmbuf_data_len(m) < sizeof(*eth)) {
                rte_pktmbuf_free(m);
                rx_short_eth++;
                rx_drop++;
                continue;
            }
            data = rte_pktmbuf_mtod(m, uint8_t *);
            eth = (struct rte_ether_hdr *)data;
            if (eth->ether_type != rte_cpu_to_be_16(ether_type)) {
                rte_pktmbuf_free(m);
                rx_etype_mismatch++;
                continue;
            }
            plen = (uint16_t)(rte_pktmbuf_pkt_len(m) - sizeof(*eth));
            if (plen != FC_RUNTIME_PAYLOAD_LEN) {
                rte_pktmbuf_free(m);
                rx_len_mismatch++;
                rx_drop++;
                continue;
            }
            if (!fc_runtime_is_packet(data + sizeof(*eth), FC_RUNTIME_PAYLOAD_LEN)) {
                rte_pktmbuf_free(m);
                rx_non_runtime++;
                rx_drop++;
                continue;
            }

            rx_ok++;
            should_reply = fc_runtime_handle(data + sizeof(*eth), FC_RUNTIME_PAYLOAD_LEN);
            if (should_reply) {
                struct rte_ether_addr src = eth->src_addr;
                eth->src_addr = dst_mac;
                eth->dst_addr = src;
                if (rte_eth_tx_burst(port, txq, &m, 1) == 1) {
                    tx_ok++;
                    continue;
                }
                tx_drop++;
            }
            rte_pktmbuf_free(m);
        }
    }

    printf("runtime_dpdk_server stop rx_ok=%" PRIu64 " tx_ok=%" PRIu64 " rx_drop=%" PRIu64
           " tx_drop=%" PRIu64 "\n",
           rx_ok, tx_ok, rx_drop, tx_drop);
    if (obs_enabled()) {
        printf("runtime_dpdk_server obs short_eth=%" PRIu64 " etype_mismatch=%" PRIu64
               " len_mismatch=%" PRIu64 " non_runtime=%" PRIu64 "\n",
               rx_short_eth, rx_etype_mismatch, rx_len_mismatch, rx_non_runtime);
    }
    rte_eth_dev_stop(port);
    rte_eth_dev_close(port);
    fc_runtime_fini();
    free(eal_extra_dup);
    return 0;
}
