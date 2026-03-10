#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>

#include <rte_byteorder.h>
#include <rte_cycles.h>
#include <rte_ethdev.h>
#include <rte_ip.h>
#include <rte_mbuf.h>

#include "runtime_dpdk_transport.h"

struct fc_srv6_hdr {
    uint8_t next_hdr;
    uint8_t hdr_ext_len;
    uint8_t routing_type;
    uint8_t segments_left;
    uint8_t last_entry;
    uint8_t flags;
    rte_be16_t tag;
} __attribute__((packed));

struct rx_payload_view {
    const uint8_t *payload;
    uint16_t payload_len;
};

static int bytes_all_zero(const uint8_t *p, size_t n)
{
    size_t i;
    if (!p)
        return 1;
    for (i = 0; i < n; i++) {
        if (p[i] != 0)
            return 0;
    }
    return 1;
}

static uint16_t transport_rx_burst_size(const struct fc_runtime_dpdk_transport *t)
{
    if (!t || t->cfg.rx_burst_size == 0)
        return 32;
    return t->cfg.rx_burst_size;
}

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

static void obs_log_mismatch(const char *tag,
                             const struct fc_runtime_hdr *exp,
                             const struct fc_runtime_hdr *got)
{
    if (!obs_enabled() || !exp || !got)
        return;
    fprintf(stderr,
            "[dpdk-obs] %s exp(req=%u op=%u sess=%u magic=0x%08x ver=%u) "
            "got(req=%u op=%u sess=%u magic=0x%08x ver=%u)\n",
            tag,
            exp->req_id, exp->opcode, exp->session_id, exp->magic, exp->version,
            got->req_id, got->opcode, got->session_id, got->magic, got->version);
}

int fc_runtime_dpdk_transport_init(struct fc_runtime_dpdk_transport *t,
                                   const struct fc_runtime_dpdk_transport_cfg *cfg)
{
    if (!t || !cfg || !cfg->mbuf_pool)
        return -1;
    memset(t, 0, sizeof(*t));
    t->cfg = *cfg;
    if (t->cfg.ether_type == 0)
        t->cfg.ether_type = FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE;
    if (t->cfg.rx_burst_size == 0)
        t->cfg.rx_burst_size = 32;
    if (t->cfg.carrier > FC_RUNTIME_DPDK_CARRIER_SRV6)
        t->cfg.carrier = FC_RUNTIME_DPDK_CARRIER_ETH;
    if (t->cfg.udp_src_port == 0)
        t->cfg.udp_src_port = FC_RUNTIME_DPDK_DEFAULT_UDP_SRC_PORT;
    if (t->cfg.udp_dst_port == 0)
        t->cfg.udp_dst_port = FC_RUNTIME_DPDK_DEFAULT_UDP_DST_PORT;
    if (t->cfg.ipv4_src_addr_be == 0)
        t->cfg.ipv4_src_addr_be = rte_cpu_to_be_32((10u << 24) | 1u);
    if (t->cfg.ipv4_dst_addr_be == 0)
        t->cfg.ipv4_dst_addr_be = rte_cpu_to_be_32((10u << 24) | 2u);
    if (bytes_all_zero(t->cfg.ipv6_src_addr, sizeof(t->cfg.ipv6_src_addr))) {
        static const uint8_t def_src[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        memcpy(t->cfg.ipv6_src_addr, def_src, sizeof(def_src));
    }
    if (bytes_all_zero(t->cfg.ipv6_dst_addr, sizeof(t->cfg.ipv6_dst_addr))) {
        static const uint8_t def_dst[16] = {0xfd, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
        memcpy(t->cfg.ipv6_dst_addr, def_dst, sizeof(def_dst));
    }
    if (bytes_all_zero(t->cfg.srv6_segment, sizeof(t->cfg.srv6_segment)))
        memcpy(t->cfg.srv6_segment, t->cfg.ipv6_dst_addr, sizeof(t->cfg.srv6_segment));
    return 0;
}

static int parse_rx_payload(const struct fc_runtime_dpdk_transport *t,
                            const struct rte_mbuf *m,
                            struct rx_payload_view *out)
{
    const uint8_t *data;
    const struct rte_ether_hdr *eth;
    const uint8_t *p;
    uint32_t remain;
    uint16_t etype;

    if (!t || !m || !out)
        return -1;
    if (rte_pktmbuf_pkt_len(m) < sizeof(*eth))
        return -1;
    data = rte_pktmbuf_mtod(m, const uint8_t *);
    eth = (const struct rte_ether_hdr *)data;
    etype = rte_be_to_cpu_16(eth->ether_type);
    p = data + sizeof(*eth);
    remain = rte_pktmbuf_pkt_len(m) - sizeof(*eth);

    if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_ETH) {
        if (eth->ether_type != rte_cpu_to_be_16(t->cfg.ether_type))
            return -2;
        out->payload = p;
        out->payload_len = (uint16_t)remain;
        return 0;
    }

    if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV4) {
        const struct rte_ipv4_hdr *ip4;
        const struct rte_udp_hdr *udp;
        uint16_t ihl;
        uint16_t udp_len;
        if (etype != RTE_ETHER_TYPE_IPV4 || remain < sizeof(*ip4))
            return -2;
        ip4 = (const struct rte_ipv4_hdr *)p;
        ihl = (uint16_t)((ip4->version_ihl & 0x0fu) * 4u);
        if (ihl < sizeof(*ip4) || remain < (uint32_t)ihl + sizeof(*udp))
            return -1;
        if (ip4->next_proto_id != IPPROTO_UDP)
            return -2;
        udp = (const struct rte_udp_hdr *)(p + ihl);
        if (udp->dst_port != rte_cpu_to_be_16(t->cfg.udp_src_port))
            return -2;
        udp_len = rte_be_to_cpu_16(udp->dgram_len);
        if (udp_len < sizeof(*udp) || remain < (uint32_t)ihl + udp_len)
            return -1;
        out->payload = (const uint8_t *)(udp + 1);
        out->payload_len = (uint16_t)(udp_len - sizeof(*udp));
        return 0;
    }

    if (etype != RTE_ETHER_TYPE_IPV6 || remain < sizeof(struct rte_ipv6_hdr))
        return -2;

    {
        const struct rte_ipv6_hdr *ip6 = (const struct rte_ipv6_hdr *)p;
        const struct rte_udp_hdr *udp = NULL;
        const uint8_t *l4 = p + sizeof(*ip6);
        uint32_t l4_remain = remain - sizeof(*ip6);
        uint8_t nh = ip6->proto;

        if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV6) {
            if (nh != IPPROTO_UDP || l4_remain < sizeof(*udp))
                return -2;
            udp = (const struct rte_udp_hdr *)l4;
        } else {
            const struct fc_srv6_hdr *srh;
            uint16_t srh_bytes;
            if (nh != IPPROTO_ROUTING || l4_remain < sizeof(*srh))
                return -2;
            srh = (const struct fc_srv6_hdr *)l4;
            if (srh->routing_type != 4 || srh->next_hdr != IPPROTO_UDP)
                return -2;
            srh_bytes = (uint16_t)((srh->hdr_ext_len + 1u) * 8u);
            if (srh_bytes < sizeof(*srh) || l4_remain < (uint32_t)srh_bytes + sizeof(*udp))
                return -1;
            udp = (const struct rte_udp_hdr *)(l4 + srh_bytes);
            l4_remain -= srh_bytes;
        }

        if (udp->dst_port != rte_cpu_to_be_16(t->cfg.udp_src_port))
            return -2;
        {
            uint16_t udp_len = rte_be_to_cpu_16(udp->dgram_len);
            if (udp_len < sizeof(*udp) || l4_remain < udp_len)
                return -1;
            out->payload = (const uint8_t *)(udp + 1);
            out->payload_len = (uint16_t)(udp_len - sizeof(*udp));
        }
    }
    return 0;
}

static int dpdk_send_one(struct fc_runtime_dpdk_transport *t,
                         const uint8_t *payload,
                         uint16_t payload_len)
{
    struct rte_mbuf *m;
    struct rte_ether_hdr *eth;
    uint8_t *data;
    uint16_t frame_len;
    uint16_t sent;
    uint16_t l3_len = 0;
    uint16_t l4_len = 0;

    if (!t || !payload || payload_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;

    m = rte_pktmbuf_alloc(t->cfg.mbuf_pool);
    if (!m) {
        t->tx_drop++;
        return -1;
    }

    if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_ETH) {
        l3_len = 0;
        l4_len = 0;
    } else if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV4) {
        l3_len = sizeof(struct rte_ipv4_hdr);
        l4_len = sizeof(struct rte_udp_hdr);
    } else if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV6) {
        l3_len = sizeof(struct rte_ipv6_hdr);
        l4_len = sizeof(struct rte_udp_hdr);
    } else {
        l3_len = (uint16_t)(sizeof(struct rte_ipv6_hdr) + 24u);
        l4_len = sizeof(struct rte_udp_hdr);
    }

    frame_len = (uint16_t)(sizeof(struct rte_ether_hdr) + l3_len + l4_len + payload_len);
    data = rte_pktmbuf_append(m, frame_len);
    if (!data) {
        rte_pktmbuf_free(m);
        t->tx_drop++;
        return -1;
    }

    eth = (struct rte_ether_hdr *)data;
    eth->src_addr = t->cfg.src_mac;
    eth->dst_addr = t->cfg.dst_mac;
    if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_ETH) {
        eth->ether_type = rte_cpu_to_be_16(t->cfg.ether_type);
        memcpy(data + sizeof(*eth), payload, payload_len);
    } else if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV4) {
        struct rte_ipv4_hdr *ip4 = (struct rte_ipv4_hdr *)(data + sizeof(*eth));
        struct rte_udp_hdr *udp = (struct rte_udp_hdr *)((uint8_t *)ip4 + sizeof(*ip4));
        eth->ether_type = rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV4);
        memset(ip4, 0, sizeof(*ip4));
        ip4->version_ihl = RTE_IPV4_VHL_DEF;
        ip4->time_to_live = 64;
        ip4->next_proto_id = IPPROTO_UDP;
        ip4->src_addr = t->cfg.ipv4_src_addr_be;
        ip4->dst_addr = t->cfg.ipv4_dst_addr_be;
        ip4->total_length = rte_cpu_to_be_16((uint16_t)(sizeof(*ip4) + sizeof(*udp) + payload_len));
        ip4->hdr_checksum = rte_ipv4_cksum(ip4);
        udp->src_port = rte_cpu_to_be_16(t->cfg.udp_src_port);
        udp->dst_port = rte_cpu_to_be_16(t->cfg.udp_dst_port);
        udp->dgram_len = rte_cpu_to_be_16((uint16_t)(sizeof(*udp) + payload_len));
        udp->dgram_cksum = 0;
        memcpy((uint8_t *)(udp + 1), payload, payload_len);
    } else if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV6) {
        struct rte_ipv6_hdr *ip6 = (struct rte_ipv6_hdr *)(data + sizeof(*eth));
        struct rte_udp_hdr *udp = (struct rte_udp_hdr *)((uint8_t *)ip6 + sizeof(*ip6));
        eth->ether_type = rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV6);
        memset(ip6, 0, sizeof(*ip6));
        ip6->vtc_flow = rte_cpu_to_be_32(6u << 28);
        ip6->payload_len = rte_cpu_to_be_16((uint16_t)(sizeof(*udp) + payload_len));
        ip6->proto = IPPROTO_UDP;
        ip6->hop_limits = 64;
        memcpy(ip6->src_addr, t->cfg.ipv6_src_addr, 16);
        memcpy(ip6->dst_addr, t->cfg.ipv6_dst_addr, 16);
        udp->src_port = rte_cpu_to_be_16(t->cfg.udp_src_port);
        udp->dst_port = rte_cpu_to_be_16(t->cfg.udp_dst_port);
        udp->dgram_len = rte_cpu_to_be_16((uint16_t)(sizeof(*udp) + payload_len));
        memcpy((uint8_t *)(udp + 1), payload, payload_len);
        udp->dgram_cksum = 0;
        udp->dgram_cksum = rte_ipv6_udptcp_cksum(ip6, udp);
    } else {
        struct rte_ipv6_hdr *ip6 = (struct rte_ipv6_hdr *)(data + sizeof(*eth));
        struct fc_srv6_hdr *srh = (struct fc_srv6_hdr *)((uint8_t *)ip6 + sizeof(*ip6));
        uint8_t *seg = (uint8_t *)(srh + 1);
        struct rte_udp_hdr *udp = (struct rte_udp_hdr *)(seg + 16);
        eth->ether_type = rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV6);
        memset(ip6, 0, sizeof(*ip6));
        ip6->vtc_flow = rte_cpu_to_be_32(6u << 28);
        ip6->payload_len = rte_cpu_to_be_16((uint16_t)(24u + sizeof(*udp) + payload_len));
        ip6->proto = IPPROTO_ROUTING;
        ip6->hop_limits = 64;
        memcpy(ip6->src_addr, t->cfg.ipv6_src_addr, 16);
        memcpy(ip6->dst_addr, t->cfg.srv6_segment, 16);
        memset(srh, 0, sizeof(*srh));
        srh->next_hdr = IPPROTO_UDP;
        srh->hdr_ext_len = 2;
        srh->routing_type = 4;
        srh->segments_left = 0;
        srh->last_entry = 0;
        memcpy(seg, t->cfg.srv6_segment, 16);
        udp->src_port = rte_cpu_to_be_16(t->cfg.udp_src_port);
        udp->dst_port = rte_cpu_to_be_16(t->cfg.udp_dst_port);
        udp->dgram_len = rte_cpu_to_be_16((uint16_t)(sizeof(*udp) + payload_len));
        memcpy((uint8_t *)(udp + 1), payload, payload_len);
        udp->dgram_cksum = 0;
        udp->dgram_cksum = rte_ipv6_udptcp_cksum(ip6, udp);
    }

    sent = rte_eth_tx_burst(t->cfg.port_id, t->cfg.tx_queue_id, &m, 1);
    if (sent != 1) {
        rte_pktmbuf_free(m);
        t->tx_drop++;
        return -1;
    }
    t->tx_pkts++;
    return 0;
}

int fc_runtime_dpdk_exchange(const uint8_t *tx_payload,
                             uint16_t tx_len,
                             uint8_t *rx_payload,
                             uint16_t *rx_len,
                             uint32_t timeout_ms,
                             void *arg)
{
    struct fc_runtime_dpdk_transport *t = (struct fc_runtime_dpdk_transport *)arg;
    const struct fc_runtime_hdr *expect_h;
    uint64_t start_tsc;
    uint64_t now_tsc;
    uint64_t timeout_tsc;
    uint64_t hz;
    struct rte_mbuf *rx_pkts[64];
    uint16_t nb_rx;
    uint16_t i;
    uint16_t burst_sz;

    if (!t || !tx_payload || tx_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;
    expect_h = (const struct fc_runtime_hdr *)tx_payload;
    if (rx_len)
        *rx_len = 0;

    if (dpdk_send_one(t, tx_payload, tx_len) != 0)
        return -1;

    if (!rx_payload || !rx_len || timeout_ms == 0)
        return 0;

    hz = rte_get_timer_hz();
    start_tsc = rte_get_timer_cycles();
    timeout_tsc = start_tsc + ((uint64_t)timeout_ms * hz) / 1000u;
    burst_sz = transport_rx_burst_size(t);
    if (burst_sz > RTE_DIM(rx_pkts))
        burst_sz = RTE_DIM(rx_pkts);

    while (1) {
        nb_rx = rte_eth_rx_burst(t->cfg.port_id, t->cfg.rx_queue_id, rx_pkts, burst_sz);
        if (nb_rx > 0) {
            for (i = 0; i < nb_rx; i++) {
                struct rte_mbuf *m = rx_pkts[i];
                const struct rte_ether_hdr *eth;
                const uint8_t *data;
                const struct fc_runtime_hdr *rh;
                struct rx_payload_view view;
                int prc;

                if (rte_pktmbuf_data_len(m) < sizeof(struct rte_ether_hdr)) {
                    rte_pktmbuf_free(m);
                    t->rx_short_eth++;
                    t->rx_drop++;
                    continue;
                }
                data = rte_pktmbuf_mtod(m, const uint8_t *);
                eth = (const struct rte_ether_hdr *)data;
                prc = parse_rx_payload(t, m, &view);
                if (prc == -2) {
                    rte_pktmbuf_free(m);
                    if (t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_ETH &&
                        eth->ether_type != rte_cpu_to_be_16(t->cfg.ether_type))
                        t->rx_etype_mismatch++;
                    else if (t->cfg.carrier != FC_RUNTIME_DPDK_CARRIER_ETH &&
                             ((t->cfg.carrier == FC_RUNTIME_DPDK_CARRIER_IPV4 &&
                               eth->ether_type != rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV4)) ||
                              (t->cfg.carrier != FC_RUNTIME_DPDK_CARRIER_IPV4 &&
                               eth->ether_type != rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV6))))
                        t->rx_etype_mismatch++;
                    else
                        t->rx_drop++;
                    continue;
                }
                if (prc != 0 || view.payload_len != FC_RUNTIME_PAYLOAD_LEN) {
                    rte_pktmbuf_free(m);
                    t->rx_len_mismatch++;
                    t->rx_drop++;
                    continue;
                }
                rh = (const struct fc_runtime_hdr *)view.payload;
                if (rh->magic != expect_h->magic) {
                    t->rx_magic_mismatch++;
                    obs_log_mismatch("magic_mismatch", expect_h, rh);
                    rte_pktmbuf_free(m);
                    t->rx_drop++;
                    continue;
                }
                if (rh->version != expect_h->version) {
                    t->rx_version_mismatch++;
                    obs_log_mismatch("version_mismatch", expect_h, rh);
                    rte_pktmbuf_free(m);
                    t->rx_drop++;
                    continue;
                }
                if (rh->req_id != expect_h->req_id) {
                    t->rx_reqid_mismatch++;
                    obs_log_mismatch("reqid_mismatch", expect_h, rh);
                    rte_pktmbuf_free(m);
                    t->rx_drop++;
                    continue;
                }
                if (rh->opcode != expect_h->opcode) {
                    t->rx_opcode_mismatch++;
                    obs_log_mismatch("opcode_mismatch", expect_h, rh);
                    rte_pktmbuf_free(m);
                    t->rx_drop++;
                    continue;
                }
                if (rh->session_id != expect_h->session_id) {
                    t->rx_session_mismatch++;
                    obs_log_mismatch("session_mismatch", expect_h, rh);
                    rte_pktmbuf_free(m);
                    t->rx_drop++;
                    continue;
                }
                memcpy(rx_payload, view.payload, FC_RUNTIME_PAYLOAD_LEN);
                *rx_len = FC_RUNTIME_PAYLOAD_LEN;
                t->rx_pkts++;
                rte_pktmbuf_free(m);
                for (i = (uint16_t)(i + 1); i < nb_rx; i++)
                    rte_pktmbuf_free(rx_pkts[i]);
                return 0;
            }
            continue;
        }

        now_tsc = rte_get_timer_cycles();
        if (now_tsc >= timeout_tsc)
            break;
    }

    t->rx_timeout++;
    if (obs_enabled()) {
        fprintf(stderr,
                "[dpdk-obs] timeout req=%u op=%u sess=%u stats{drop=%" PRIu64
                ",short=%" PRIu64 ",etype=%" PRIu64 ",len=%" PRIu64
                ",magic=%" PRIu64 ",ver=%" PRIu64 ",req=%" PRIu64
                ",op=%" PRIu64 ",sess=%" PRIu64 ",timeout=%" PRIu64 "}\n",
                expect_h->req_id, expect_h->opcode, expect_h->session_id,
                t->rx_drop, t->rx_short_eth, t->rx_etype_mismatch, t->rx_len_mismatch,
                t->rx_magic_mismatch, t->rx_version_mismatch, t->rx_reqid_mismatch,
                t->rx_opcode_mismatch, t->rx_session_mismatch, t->rx_timeout);
    }
    return -2;
}
