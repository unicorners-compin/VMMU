#ifndef __FLOWCORE_RUNTIME_DPDK_TRANSPORT_H__
#define __FLOWCORE_RUNTIME_DPDK_TRANSPORT_H__

#include <stdint.h>

#include <rte_ether.h>
#include <rte_mempool.h>

#include "runtime.h"

#define FC_RUNTIME_DPDK_DEFAULT_ETHER_TYPE 0x88B5u
#define FC_RUNTIME_DPDK_DEFAULT_UDP_SRC_PORT 9000u
#define FC_RUNTIME_DPDK_DEFAULT_UDP_DST_PORT 9001u

enum fc_runtime_dpdk_carrier {
    FC_RUNTIME_DPDK_CARRIER_ETH = 0,
    FC_RUNTIME_DPDK_CARRIER_IPV4 = 1,
    FC_RUNTIME_DPDK_CARRIER_IPV6 = 2,
    FC_RUNTIME_DPDK_CARRIER_SRV6 = 3,
};

struct fc_runtime_dpdk_transport_cfg {
    uint16_t port_id;
    uint16_t tx_queue_id;
    uint16_t rx_queue_id;
    struct rte_mempool *mbuf_pool;
    struct rte_ether_addr src_mac;
    struct rte_ether_addr dst_mac;
    uint16_t ether_type;
    uint16_t rx_burst_size;
    uint8_t carrier;
    uint16_t udp_src_port;
    uint16_t udp_dst_port;
    uint32_t ipv4_src_addr_be;
    uint32_t ipv4_dst_addr_be;
    uint8_t ipv6_src_addr[16];
    uint8_t ipv6_dst_addr[16];
    uint8_t srv6_segment[16];
};

struct fc_runtime_dpdk_transport {
    struct fc_runtime_dpdk_transport_cfg cfg;
    uint64_t tx_pkts;
    uint64_t rx_pkts;
    uint64_t tx_drop;
    uint64_t rx_drop;
    uint64_t rx_short_eth;
    uint64_t rx_etype_mismatch;
    uint64_t rx_len_mismatch;
    uint64_t rx_magic_mismatch;
    uint64_t rx_version_mismatch;
    uint64_t rx_reqid_mismatch;
    uint64_t rx_opcode_mismatch;
    uint64_t rx_session_mismatch;
    uint64_t rx_timeout;
};

/*
 * MVP note:
 * - current transport context is not internally synchronized.
 * - caller should serialize access per transport instance.
 */
int fc_runtime_dpdk_transport_init(struct fc_runtime_dpdk_transport *t,
                                   const struct fc_runtime_dpdk_transport_cfg *cfg);

int fc_runtime_dpdk_exchange(const uint8_t *tx_payload,
                             uint16_t tx_len,
                             uint8_t *rx_payload,
                             uint16_t *rx_len,
                             uint32_t timeout_ms,
                             void *arg);

#endif
