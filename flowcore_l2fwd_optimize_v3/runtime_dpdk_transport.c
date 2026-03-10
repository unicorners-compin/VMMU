#include <string.h>
#include <stdio.h>
#include <inttypes.h>

#include <rte_byteorder.h>
#include <rte_cycles.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>

#include "runtime_dpdk_transport.h"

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

    if (!t || !payload || payload_len != FC_RUNTIME_PAYLOAD_LEN)
        return -1;

    m = rte_pktmbuf_alloc(t->cfg.mbuf_pool);
    if (!m) {
        t->tx_drop++;
        return -1;
    }

    frame_len = (uint16_t)(sizeof(struct rte_ether_hdr) + payload_len);
    data = rte_pktmbuf_append(m, frame_len);
    if (!data) {
        rte_pktmbuf_free(m);
        t->tx_drop++;
        return -1;
    }

    eth = (struct rte_ether_hdr *)data;
    eth->src_addr = t->cfg.src_mac;
    eth->dst_addr = t->cfg.dst_mac;
    eth->ether_type = rte_cpu_to_be_16(t->cfg.ether_type);
    memcpy(data + sizeof(*eth), payload, payload_len);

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
                uint16_t plen;

                if (rte_pktmbuf_data_len(m) < sizeof(struct rte_ether_hdr)) {
                    rte_pktmbuf_free(m);
                    t->rx_short_eth++;
                    t->rx_drop++;
                    continue;
                }
                data = rte_pktmbuf_mtod(m, const uint8_t *);
                eth = (const struct rte_ether_hdr *)data;
                if (eth->ether_type != rte_cpu_to_be_16(t->cfg.ether_type)) {
                    rte_pktmbuf_free(m);
                    t->rx_etype_mismatch++;
                    continue;
                }
                plen = (uint16_t)(rte_pktmbuf_pkt_len(m) - sizeof(struct rte_ether_hdr));
                if (plen != FC_RUNTIME_PAYLOAD_LEN) {
                    rte_pktmbuf_free(m);
                    t->rx_len_mismatch++;
                    t->rx_drop++;
                    continue;
                }
                rh = (const struct fc_runtime_hdr *)(data + sizeof(*eth));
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
                memcpy(rx_payload, data + sizeof(*eth), FC_RUNTIME_PAYLOAD_LEN);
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
