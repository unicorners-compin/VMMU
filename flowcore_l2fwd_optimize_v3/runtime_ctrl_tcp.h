#ifndef FC_RUNTIME_CTRL_TCP_H
#define FC_RUNTIME_CTRL_TCP_H

#include <stdint.h>

#define FC_CTRL_TCP_MAGIC 0x46435443u /* "FCTC" */
#define FC_CTRL_TCP_VERSION 1u

enum fc_ctrl_tcp_op {
    FC_CTRL_TCP_OP_COMMIT = 1,
    FC_CTRL_TCP_OP_QUERY = 2
};

struct fc_ctrl_tcp_req {
    uint32_t magic;
    uint16_t version;
    uint16_t op;
    uint32_t session_id;
    uint32_t epoch_id;
    uint32_t expected_chunks;
    uint32_t reserved;
};

struct fc_ctrl_tcp_resp {
    uint32_t magic;
    uint16_t version;
    uint16_t op;
    int32_t status;
    uint32_t session_id;
    uint32_t epoch_id;
    uint32_t reserved;
};

#endif
