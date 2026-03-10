#include <inttypes.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_byteorder.h>
#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_ip.h>
#include <rte_mbuf.h>

#include "runtime.h"
#include "runtime_dpdk_transport.h"

static volatile sig_atomic_t g_stop = 0;

#define FC_EAL_ARGV_MAX 64

struct fc_srv6_hdr {
    uint8_t next_hdr;
    uint8_t hdr_ext_len;
    uint8_t routing_type;
    uint8_t segments_left;
    uint8_t last_entry;
    uint8_t flags;
    rte_be16_t tag;
} __attribute__((packed));

enum rx_carrier_kind {
    RX_CARRIER_ETH = 0,
    RX_CARRIER_IPV4 = 1,
    RX_CARRIER_IPV6 = 2,
    RX_CARRIER_SRV6 = 3,
};

struct rx_parse_result {
    enum rx_carrier_kind carrier;
    struct rte_ether_hdr *eth;
    struct rte_ipv4_hdr *ip4;
    struct rte_ipv6_hdr *ip6;
    struct rte_udp_hdr *udp;
    uint8_t *payload;
    uint16_t payload_len;
};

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

static int parse_payload_from_mbuf(struct rte_mbuf *m,
                                   uint16_t custom_ether_type,
                                   struct rx_parse_result *out)
{
    uint8_t *base;
    uint32_t remain;
    uint16_t etype;

    if (!m || !out)
        return -1;
    if (rte_pktmbuf_pkt_len(m) < sizeof(struct rte_ether_hdr))
        return -1;
    memset(out, 0, sizeof(*out));
    base = rte_pktmbuf_mtod(m, uint8_t *);
    out->eth = (struct rte_ether_hdr *)base;
    etype = rte_be_to_cpu_16(out->eth->ether_type);
    remain = rte_pktmbuf_pkt_len(m) - sizeof(*out->eth);

    if (etype == custom_ether_type) {
        out->carrier = RX_CARRIER_ETH;
        out->payload = base + sizeof(*out->eth);
        out->payload_len = (uint16_t)remain;
        return 0;
    }

    if (etype == RTE_ETHER_TYPE_IPV4) {
        uint8_t *p = base + sizeof(*out->eth);
        uint16_t ihl;
        uint16_t udp_len;
        out->ip4 = (struct rte_ipv4_hdr *)p;
        if (remain < sizeof(*out->ip4))
            return -1;
        ihl = (uint16_t)((out->ip4->version_ihl & 0x0fu) * 4u);
        if (ihl < sizeof(*out->ip4) || remain < (uint32_t)ihl + sizeof(struct rte_udp_hdr))
            return -1;
        if (out->ip4->next_proto_id != IPPROTO_UDP)
            return -2;
        out->udp = (struct rte_udp_hdr *)(p + ihl);
        udp_len = rte_be_to_cpu_16(out->udp->dgram_len);
        if (udp_len < sizeof(*out->udp) || remain < (uint32_t)ihl + udp_len)
            return -1;
        out->carrier = RX_CARRIER_IPV4;
        out->payload = (uint8_t *)(out->udp + 1);
        out->payload_len = (uint16_t)(udp_len - sizeof(*out->udp));
        return 0;
    }

    if (etype == RTE_ETHER_TYPE_IPV6) {
        uint8_t *p = base + sizeof(*out->eth);
        uint8_t *l4;
        uint32_t l4_remain;
        if (remain < sizeof(struct rte_ipv6_hdr))
            return -1;
        out->ip6 = (struct rte_ipv6_hdr *)p;
        l4 = p + sizeof(*out->ip6);
        l4_remain = remain - sizeof(*out->ip6);
        if (out->ip6->proto == IPPROTO_UDP) {
            uint16_t udp_len;
            if (l4_remain < sizeof(struct rte_udp_hdr))
                return -1;
            out->udp = (struct rte_udp_hdr *)l4;
            udp_len = rte_be_to_cpu_16(out->udp->dgram_len);
            if (udp_len < sizeof(*out->udp) || l4_remain < udp_len)
                return -1;
            out->carrier = RX_CARRIER_IPV6;
            out->payload = (uint8_t *)(out->udp + 1);
            out->payload_len = (uint16_t)(udp_len - sizeof(*out->udp));
            return 0;
        }
        if (out->ip6->proto == IPPROTO_ROUTING) {
            struct fc_srv6_hdr *srh;
            uint16_t srh_len;
            uint16_t udp_len;
            if (l4_remain < sizeof(*srh))
                return -1;
            srh = (struct fc_srv6_hdr *)l4;
            if (srh->routing_type != 4 || srh->next_hdr != IPPROTO_UDP)
                return -2;
            srh_len = (uint16_t)((srh->hdr_ext_len + 1u) * 8u);
            if (srh_len < sizeof(*srh) || l4_remain < (uint32_t)srh_len + sizeof(struct rte_udp_hdr))
                return -1;
            out->udp = (struct rte_udp_hdr *)(l4 + srh_len);
            l4_remain -= srh_len;
            udp_len = rte_be_to_cpu_16(out->udp->dgram_len);
            if (udp_len < sizeof(*out->udp) || l4_remain < udp_len)
                return -1;
            out->carrier = RX_CARRIER_SRV6;
            out->payload = (uint8_t *)(out->udp + 1);
            out->payload_len = (uint16_t)(udp_len - sizeof(*out->udp));
            return 0;
        }
    }
    return -2;
}

static void rewrite_reply_headers(struct rx_parse_result *p,
                                  const struct rte_ether_addr *reply_src_mac)
{
    struct rte_ether_addr src;
    if (!p || !p->eth || !reply_src_mac)
        return;
    src = p->eth->src_addr;
    p->eth->src_addr = *reply_src_mac;
    p->eth->dst_addr = src;
    if (p->carrier == RX_CARRIER_IPV4 && p->ip4 && p->udp) {
        rte_be32_t a = p->ip4->src_addr;
        rte_be16_t psrc = p->udp->src_port;
        p->ip4->src_addr = p->ip4->dst_addr;
        p->ip4->dst_addr = a;
        p->udp->src_port = p->udp->dst_port;
        p->udp->dst_port = psrc;
        p->ip4->hdr_checksum = 0;
        p->ip4->hdr_checksum = rte_ipv4_cksum(p->ip4);
        p->udp->dgram_cksum = 0;
    } else if ((p->carrier == RX_CARRIER_IPV6 || p->carrier == RX_CARRIER_SRV6) && p->ip6 && p->udp) {
        uint8_t a6[16];
        rte_be16_t psrc = p->udp->src_port;
        memcpy(a6, p->ip6->src_addr, sizeof(a6));
        memcpy(p->ip6->src_addr, p->ip6->dst_addr, sizeof(a6));
        memcpy(p->ip6->dst_addr, a6, sizeof(a6));
        p->udp->src_port = p->udp->dst_port;
        p->udp->dst_port = psrc;
        p->udp->dgram_cksum = 0;
        p->udp->dgram_cksum = rte_ipv6_udptcp_cksum(p->ip6, p->udp);
    }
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
            struct rx_parse_result parsed;
            int prc;
            int should_reply;

            if (rte_pktmbuf_data_len(m) < sizeof(struct rte_ether_hdr)) {
                rte_pktmbuf_free(m);
                rx_short_eth++;
                rx_drop++;
                continue;
            }
            prc = parse_payload_from_mbuf(m, ether_type, &parsed);
            if (prc == -2) {
                rte_pktmbuf_free(m);
                rx_etype_mismatch++;
                continue;
            }
            if (prc != 0 || parsed.payload_len != FC_RUNTIME_PAYLOAD_LEN) {
                rte_pktmbuf_free(m);
                rx_len_mismatch++;
                rx_drop++;
                continue;
            }
            if (!fc_runtime_is_packet(parsed.payload, FC_RUNTIME_PAYLOAD_LEN)) {
                rte_pktmbuf_free(m);
                rx_non_runtime++;
                rx_drop++;
                continue;
            }
            {
                const struct fc_runtime_hdr *rh = (const struct fc_runtime_hdr *)parsed.payload;
                if ((rh->flags & FC_RUNTIME_F_ACK) != 0u) {
                    rte_pktmbuf_free(m);
                    rx_non_runtime++;
                    continue;
                }
            }

            rx_ok++;
            should_reply = fc_runtime_handle(parsed.payload, FC_RUNTIME_PAYLOAD_LEN);
            if (should_reply) {
                rewrite_reply_headers(&parsed, &dst_mac);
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
