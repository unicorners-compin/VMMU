#ifndef FC_RUNTIME_CTRL_TCP_H
#define FC_RUNTIME_CTRL_TCP_H

#include <stdint.h>

#define FC_CTRL_TCP_MAGIC 0x46435443u /* "FCTC" */
#define FC_CTRL_TCP_VERSION 1u

enum fc_ctrl_tcp_op {
    FC_CTRL_TCP_OP_COMMIT = 1,
    FC_CTRL_TCP_OP_QUERY = 2
};

struct fc_ctrl_tcp_block {
    uint16_t start_chunk;
    uint16_t end_chunk;
} __attribute__((packed));

struct fc_ctrl_tcp_req {
    uint32_t magic;
    uint16_t version;
    uint16_t op;
    uint16_t session_id;
    uint16_t generation;
    uint32_t epoch_id;
    uint32_t req_id;
    uint32_t region_id;
    uint32_t region_size;
    uint64_t vaddr;
    uint16_t end_chunk;
    uint16_t total_chunks;
    uint8_t peer_ip[16];
    uint32_t reserved;
} __attribute__((packed));

struct fc_ctrl_tcp_resp {
    uint32_t magic;
    uint16_t version;
    uint16_t op;
    int32_t status;
    uint16_t session_id;
    uint16_t generation;
    uint32_t region_id;
    uint32_t epoch_id;
    uint32_t contiguous_chunks;
    uint16_t highest_seen_chunk;
    uint16_t total_chunks;
    uint16_t received_chunks;
    uint16_t missing_nr;
    uint16_t reserved16;
    struct fc_ctrl_tcp_block missing[16];
    uint32_t reserved;
} __attribute__((packed));

#endif
