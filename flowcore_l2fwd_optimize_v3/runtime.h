#ifndef __FLOWCORE_RUNTIME_H__
#define __FLOWCORE_RUNTIME_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FC_RUNTIME_MAGIC 0x46524354u
#define FC_RUNTIME_VERSION 1u

/*
 * Runtime frame register model (strict ABI):
 * - reg0: 64B VMMU semantic/control header
 * - reg1..reg16: 16 x 64B = 1024B payload area
 * Total fixed wire payload: 1088B
 *
 * Note:
 * - reg0 wire length is always fixed to 64B.
 * - semantic usage inside reg0 can be opcode-specific, i.e. some fields may
 *   be ignored for certain opcodes, but wire ABI cannot change.
 */
#define FC_RUNTIME_REG_BYTES 64u
#define FC_RUNTIME_REG_TOTAL 17u
#define FC_RUNTIME_REG_CTRL 1u
#define FC_RUNTIME_REG_PAYLOAD (FC_RUNTIME_REG_TOTAL - FC_RUNTIME_REG_CTRL)

#define FC_RUNTIME_HDR_LEN (FC_RUNTIME_REG_CTRL * FC_RUNTIME_REG_BYTES)
#define FC_RUNTIME_DATA_MAX (FC_RUNTIME_REG_PAYLOAD * FC_RUNTIME_REG_BYTES)
#define FC_RUNTIME_PAYLOAD_LEN (FC_RUNTIME_REG_TOTAL * FC_RUNTIME_REG_BYTES)
#define FC_RUNTIME_ACK_EXT_TYPE_SACK 1u
#define FC_RUNTIME_MAX_SACK_BLOCKS 32u
#define FC_RUNTIME_CTRL_MAX_MISSING_BLOCKS 16u

enum fc_runtime_opcode {
    FC_RUNTIME_OP_REMOTE_MALLOC = 1,
    FC_RUNTIME_OP_WRITE = 2,
    FC_RUNTIME_OP_READ = 3,
    FC_RUNTIME_OP_FREE = 4,
    FC_RUNTIME_OP_WRITE_UNRELIABLE = 5,
    FC_RUNTIME_OP_COMMIT = 6,
    FC_RUNTIME_OP_QUERY = 7,
};
#define FC_RUNTIME_OP_MAX FC_RUNTIME_OP_QUERY

enum fc_runtime_flag {
    FC_RUNTIME_F_ACK = 1u << 0,
    FC_RUNTIME_F_COMPLETE = 1u << 1,
    FC_RUNTIME_F_EPOCH_LAST = 1u << 2,
};

enum fc_runtime_status {
    FC_RUNTIME_OK = 0,
    FC_RUNTIME_EINVAL = 1,
    FC_RUNTIME_ENOMEM = 2,
    FC_RUNTIME_ENOTFOUND = 3,
    FC_RUNTIME_ERANGE = 4,
    FC_RUNTIME_ENOSPACE = 5,
    FC_RUNTIME_EUNSUPPORTED = 6,
    FC_RUNTIME_EREPLAY = 7,
    FC_RUNTIME_ELATE_REPLAY = 8,
};

struct fc_runtime_hdr {
    uint32_t magic;
    uint8_t version;
    uint8_t opcode;
    uint16_t flags;
    uint32_t req_id;
    uint32_t status;
    uint8_t peer_ip[16];
    uint64_t vaddr;
    uint32_t offset;
    uint32_t size;
    uint32_t region_id;
    uint16_t generation;
    uint16_t chunk_id;
    uint16_t total_chunks;
    uint16_t data_len;
    uint16_t ack_window;
    uint16_t session_id;
} __attribute__((packed));

_Static_assert(FC_RUNTIME_HDR_LEN == 64u, "reg0 must be exactly 64B");
_Static_assert(FC_RUNTIME_DATA_MAX == 1024u, "reg1..reg16 must be exactly 1024B");
_Static_assert(FC_RUNTIME_PAYLOAD_LEN == 1088u, "runtime wire payload must be exactly 1088B");
_Static_assert(sizeof(struct fc_runtime_hdr) == FC_RUNTIME_HDR_LEN,
               "fc_runtime_hdr must be exactly reg0 (64B)");

int fc_runtime_init(size_t heap_bytes, uint64_t base_offset);
void fc_runtime_fini(void);

struct fc_runtime_sack_block {
    uint16_t start_chunk;
    uint16_t end_chunk;
} __attribute__((packed));

struct fc_runtime_ack_ext {
    uint16_t type;
    uint16_t nr_blocks;
    uint16_t cumulative_ack;
    uint16_t highest_seen;
    struct fc_runtime_sack_block blocks[FC_RUNTIME_MAX_SACK_BLOCKS];
} __attribute__((packed));

bool fc_runtime_is_packet(const uint8_t *payload, uint16_t payload_len);
/* return 1: reply this packet; return 0: no immediate reply */
int fc_runtime_handle(uint8_t *payload, uint16_t payload_len);

struct fc_runtime_ctrl_result {
    uint32_t contiguous_chunks;
    uint16_t highest_seen_chunk;
    uint16_t total_chunks;
    uint16_t received_chunks;
    uint32_t region_size;
    uint16_t missing_nr;
    struct fc_runtime_sack_block missing[FC_RUNTIME_CTRL_MAX_MISSING_BLOCKS];
};

struct fc_runtime_stats {
    uint64_t req_total;
    uint64_t replay_total;
    uint64_t replay_by_opcode[FC_RUNTIME_OP_MAX + 1];
    uint64_t replay_late_total;
    uint64_t replay_late_by_opcode[FC_RUNTIME_OP_MAX + 1];
    uint64_t session_used;
    uint64_t session_with_replay;
    uint16_t max_replay_session_id;
    uint64_t max_replay_session_count;
};

int fc_runtime_ctrl_commit(uint32_t region_id, uint16_t generation, uint16_t end_chunk,
                           struct fc_runtime_ctrl_result *out);
int fc_runtime_ctrl_query(uint32_t region_id, uint16_t generation,
                          struct fc_runtime_ctrl_result *out);
void fc_runtime_get_stats(struct fc_runtime_stats *out);
void fc_runtime_reset_stats(void);

#endif
