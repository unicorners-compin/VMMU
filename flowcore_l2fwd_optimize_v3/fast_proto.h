#ifndef __FAST_PROTO_H__
#define __FAST_PROTO_H__

#include <stdint.h>

#define FAST_PROTO_MAGIC 0x46535450u /* FSTP */
#define FAST_PROTO_VERSION 1u

#define FAST_PKT_PAYLOAD 1024u
#define FAST_PKT_HDR 64u
#define FAST_PKT_SIZE (FAST_PKT_HDR + FAST_PKT_PAYLOAD)

enum fast_pkt_type {
    FAST_PKT_DATA = 1,
    FAST_PKT_NACK = 2,
    FAST_PKT_FIN = 3,
    FAST_PKT_FINACK = 4
};

struct fast_range {
    uint32_t start;
    uint32_t end;
} __attribute__((packed));

#define FAST_NACK_MAX_RANGES 5u

struct fast_hdr {
    uint32_t magic;
    uint8_t version;
    uint8_t type;
    uint16_t flags;
    uint32_t session_id;
    uint32_t seq;
    uint32_t total_pkts;
    uint32_t total_bytes;
    uint16_t range_nr;
    uint16_t reserved16;
    struct fast_range ranges[FAST_NACK_MAX_RANGES];
} __attribute__((packed));

#endif
