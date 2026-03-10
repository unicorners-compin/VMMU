#include <errno.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>

#include "runtime.h"
#include "runtime_dpdk_transport.h"
#include "vmmu_api.h"

enum demo_transport_mode {
    DEMO_TRANSPORT_MOCK = 0,
    DEMO_TRANSPORT_DPDK = 1,
};

#define FC_EAL_ARGV_MAX 64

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

static int parse_transport_mode(const char *s, enum demo_transport_mode *out)
{
    if (!s || !out)
        return -1;
    if (strcmp(s, "mock") == 0) {
        *out = DEMO_TRANSPORT_MOCK;
        return 0;
    }
    if (strcmp(s, "dpdk") == 0) {
        *out = DEMO_TRANSPORT_DPDK;
        return 0;
    }
    return -1;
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

static int parse_carrier_env(const char *name, uint8_t *out)
{
    const char *v = getenv(name);
    if (!out)
        return -1;
    if (!v || v[0] == '\0' || strcmp(v, "eth") == 0) {
        *out = FC_RUNTIME_DPDK_CARRIER_ETH;
        return 0;
    }
    if (strcmp(v, "ipv4") == 0) {
        *out = FC_RUNTIME_DPDK_CARRIER_IPV4;
        return 0;
    }
    if (strcmp(v, "ipv6") == 0) {
        *out = FC_RUNTIME_DPDK_CARRIER_IPV6;
        return 0;
    }
    if (strcmp(v, "srv6") == 0) {
        *out = FC_RUNTIME_DPDK_CARRIER_SRV6;
        return 0;
    }
    return -1;
}

static int parse_ipv4_env(const char *name, uint32_t *out_be)
{
    const char *v = getenv(name);
    struct in_addr addr;
    if (!out_be)
        return -1;
    if (!v || v[0] == '\0')
        return 0;
    if (inet_pton(AF_INET, v, &addr) != 1)
        return -1;
    *out_be = addr.s_addr;
    return 0;
}

static int parse_ipv6_env(const char *name, uint8_t *out16)
{
    const char *v = getenv(name);
    struct in6_addr addr6;
    if (!out16)
        return -1;
    if (!v || v[0] == '\0')
        return 0;
    if (inet_pton(AF_INET6, v, &addr6) != 1)
        return -1;
    memcpy(out16, &addr6, 16);
    return 0;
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

static int setup_dpdk_port(uint16_t port_id,
                           uint16_t rxq,
                           uint16_t txq,
                           struct rte_mempool *mp)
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
    char *eal_argv_mock[] = {"vmmu-api-demo", "--no-huge", "--no-pci", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
    char *eal_argv_dpdk[] = {"vmmu-api-demo", "--no-huge", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
    char *eal_argv_buf[FC_EAL_ARGV_MAX];
    char *eal_extra_dup = NULL;
    const char *eal_extra = getenv("VMMU_DPDK_EAL_ARGS");
    char **eal_argv = eal_argv_mock;
    int eal_argc = (int)(sizeof(eal_argv_mock) / sizeof(eal_argv_mock[0]));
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
    enum demo_transport_mode mode = DEMO_TRANSPORT_MOCK;
    struct fc_runtime_dpdk_transport dpdk_transport;
    struct fc_runtime_dpdk_transport_cfg dpdk_cfg;
    struct rte_mempool *dpdk_mp = NULL;
    struct rte_ether_addr src_mac;
    struct rte_ether_addr dst_mac;
    uint16_t dpdk_port = 0;
    uint16_t dpdk_rxq = 0;
    uint16_t dpdk_txq = 0;
    uint16_t ether_type = FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE;
    uint16_t udp_src_port = FC_RUNTIME_DPDK_DEFAULT_UDP_SRC_PORT;
    uint16_t udp_dst_port = FC_RUNTIME_DPDK_DEFAULT_UDP_DST_PORT;
    uint8_t carrier = FC_RUNTIME_DPDK_CARRIER_ETH;
    uint32_t ipv4_src_be = 0;
    uint32_t ipv4_dst_be = 0;
    uint8_t ipv6_src[16] = {0};
    uint8_t ipv6_dst[16] = {0};
    uint8_t srv6_seg[16] = {0};
    uint32_t bytes = 4096;
    int port_started = 0;
    int err;

    if (argc > 1)
        bytes = (uint32_t)strtoul(argv[1], NULL, 10);
    if (argc > 2 && parse_transport_mode(argv[2], &mode) != 0) {
        printf("usage: %s [bytes] [mock|dpdk]\n", argv[0]);
        return 1;
    }
    if (bytes == 0) {
        printf("usage: %s [bytes] [mock|dpdk]\n", argv[0]);
        return 1;
    }

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0')
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    else
        snprintf(lcore_arg, sizeof(lcore_arg), "1");

    if (mode == DEMO_TRANSPORT_DPDK) {
        eal_argc = build_eal_argv(eal_argv_dpdk,
                                  (int)(sizeof(eal_argv_dpdk) / sizeof(eal_argv_dpdk[0])),
                                  eal_extra,
                                  eal_argv_buf,
                                  FC_EAL_ARGV_MAX,
                                  &eal_extra_dup);
        if (eal_argc < 0) {
            printf("FAIL: invalid VMMU_DPDK_EAL_ARGS\n");
            return 2;
        }
        eal_argv = eal_argv_buf;
    }

    setenv("XDG_RUNTIME_DIR", "/tmp", 1);

    if (rte_eal_init(eal_argc, eal_argv) < 0) {
        printf("FAIL: rte_eal_init\n");
        free(eal_extra_dup);
        return 2;
    }

    if (mode == DEMO_TRANSPORT_MOCK) {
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
    } else {
        if (parse_u16_env("VMMU_DPDK_PORT", &dpdk_port, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_RXQ", &dpdk_rxq, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_TXQ", &dpdk_txq, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_ETHER_TYPE", &ether_type, FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE) != 0 ||
            parse_u16_env("VMMU_DPDK_UDP_SRC_PORT", &udp_src_port, FC_RUNTIME_DPDK_DEFAULT_UDP_SRC_PORT) != 0 ||
            parse_u16_env("VMMU_DPDK_UDP_DST_PORT", &udp_dst_port, FC_RUNTIME_DPDK_DEFAULT_UDP_DST_PORT) != 0 ||
            parse_carrier_env("VMMU_DPDK_CARRIER", &carrier) != 0) {
            printf("FAIL: invalid VMMU_DPDK_* env\n");
            return 4;
        }
        if (parse_ipv4_env("VMMU_DPDK_IPV4_SRC", &ipv4_src_be) != 0 ||
            parse_ipv4_env("VMMU_DPDK_IPV4_DST", &ipv4_dst_be) != 0 ||
            parse_ipv6_env("VMMU_DPDK_IPV6_SRC", ipv6_src) != 0 ||
            parse_ipv6_env("VMMU_DPDK_IPV6_DST", ipv6_dst) != 0 ||
            parse_ipv6_env("VMMU_DPDK_SRV6_SEG", srv6_seg) != 0) {
            printf("FAIL: invalid VMMU_DPDK_IP* env\n");
            return 4;
        }
        if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
            printf("FAIL: VMMU_DPDK_DST_MAC is required in dpdk mode\n");
            return 5;
        }
        dpdk_mp = rte_pktmbuf_pool_create("vmmu_demo_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
        if (!dpdk_mp) {
            printf("FAIL: rte_pktmbuf_pool_create\n");
            return 6;
        }
        err = setup_dpdk_port(dpdk_port, dpdk_rxq, dpdk_txq, dpdk_mp);
        if (err < 0) {
            printf("FAIL: setup_dpdk_port err=%d\n", err);
            return 7;
        }
        port_started = 1;
        if (rte_eth_macaddr_get(dpdk_port, &src_mac) != 0) {
            printf("FAIL: rte_eth_macaddr_get\n");
            return 8;
        }
        memset(&dpdk_cfg, 0, sizeof(dpdk_cfg));
        dpdk_cfg.port_id = dpdk_port;
        dpdk_cfg.rx_queue_id = dpdk_rxq;
        dpdk_cfg.tx_queue_id = dpdk_txq;
        dpdk_cfg.mbuf_pool = dpdk_mp;
        dpdk_cfg.src_mac = src_mac;
        dpdk_cfg.dst_mac = dst_mac;
        dpdk_cfg.ether_type = ether_type;
        dpdk_cfg.rx_burst_size = 32;
        dpdk_cfg.carrier = carrier;
        dpdk_cfg.udp_src_port = udp_src_port;
        dpdk_cfg.udp_dst_port = udp_dst_port;
        dpdk_cfg.ipv4_src_addr_be = ipv4_src_be;
        dpdk_cfg.ipv4_dst_addr_be = ipv4_dst_be;
        memcpy(dpdk_cfg.ipv6_src_addr, ipv6_src, sizeof(ipv6_src));
        memcpy(dpdk_cfg.ipv6_dst_addr, ipv6_dst, sizeof(ipv6_dst));
        memcpy(dpdk_cfg.srv6_segment, srv6_seg, sizeof(srv6_seg));
        if (fc_runtime_dpdk_transport_init(&dpdk_transport, &dpdk_cfg) != 0) {
            printf("FAIL: fc_runtime_dpdk_transport_init\n");
            return 9;
        }
    }

    src = (uint8_t *)malloc(bytes);
    dst = (uint8_t *)malloc(bytes);
    if (!src || !dst) {
        printf("FAIL: malloc buffers\n");
        err = 10;
        goto out;
    }
    for (uint32_t i = 0; i < bytes; i++)
        src[i] = (uint8_t)(i & 0xffu);
    memset(dst, 0, bytes);

    if (mode == DEMO_TRANSPORT_DPDK)
        h = vmmu_open_dpdk(&dpdk_transport, peer_ip, 0x0bull, 1, 64, 1000);
    else
        h = vmmu_open(mock_exchange, NULL, peer_ip, 0x0bull, 1, 64, 1000);

    if (!h) {
        printf("FAIL: vmmu_open\n");
        err = 11;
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
        err = 12;
        goto out;
    }

    err = vmmu_free(h, ptr);
    if (err != FC_RUNTIME_OK) {
        printf("FAIL: vmmu_free err=%d\n", err);
        goto out;
    }

    printf("PASS: bytes=%u epoch=%u transport=%s\n",
           bytes, tok.epoch_id, mode == DEMO_TRANSPORT_DPDK ? "dpdk" : "mock");
    err = 0;

out:
    if (h)
        vmmu_close(h);
    free(src);
    free(dst);
    if (mode == DEMO_TRANSPORT_MOCK)
        fc_runtime_fini();
    if (mode == DEMO_TRANSPORT_DPDK && port_started) {
        rte_eth_dev_stop(dpdk_port);
        rte_eth_dev_close(dpdk_port);
    }
    free(eal_extra_dup);
    return err;
}
