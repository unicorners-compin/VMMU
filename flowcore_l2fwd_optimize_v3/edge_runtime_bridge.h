#ifndef __EDGE_RUNTIME_BRIDGE_H__
#define __EDGE_RUNTIME_BRIDGE_H__

#include <stdint.h>

#define MAVSIM_MAGIC 0x4d53u

struct uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    int32_t px;
    int32_t py;
    int32_t pz;
    uint32_t battery_pct;
    uint64_t cmd_ts_us;
    uint64_t state_ts_us;
};

struct cloud_cmd {
    uint32_t uav_id;
    uint32_t round_id;
    int16_t vx;
    int16_t vy;
    int16_t vz;
    int16_t yaw_rate;
    uint64_t cmd_ts_us;
};

struct mavsim_frame {
    uint16_t magic;
    uint16_t seq;
    uint16_t uav_id;
    int16_t vx;
    int16_t vy;
    int16_t vz;
    int16_t yaw_rate;
    uint16_t crc;
};

struct edge_bridge {
    uint16_t seq;
    uint32_t interval_us;
    uint64_t next_due_us;
    uint64_t frame_total;
    uint64_t frame_ok;
};

void edge_bridge_init(struct edge_bridge *b, uint32_t hz, uint64_t now_us);
int edge_bridge_apply(struct edge_bridge *b,
                      const struct cloud_cmd *cmd,
                      struct uav_state *state,
                      uint64_t now_us);

#endif
