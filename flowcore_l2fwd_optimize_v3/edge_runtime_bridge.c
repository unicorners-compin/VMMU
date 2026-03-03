#include "edge_runtime_bridge.h"

#include <stddef.h>
#include <string.h>

static uint16_t frame_crc(const struct mavsim_frame *f)
{
    const uint8_t *p = (const uint8_t *)f;
    uint16_t x = 0;
    size_t n = sizeof(*f) - sizeof(f->crc);
    size_t i;
    for (i = 0; i < n; i++)
        x = (uint16_t)(x ^ p[i]);
    return x;
}

void edge_bridge_init(struct edge_bridge *b, uint32_t hz, uint64_t now_us)
{
    if (!b)
        return;
    memset(b, 0, sizeof(*b));
    b->seq = 1;
    if (hz == 0) {
        b->interval_us = 0;
    } else {
        b->interval_us = 1000000u / hz;
        if (b->interval_us == 0)
            b->interval_us = 1;
    }
    b->next_due_us = now_us;
}

int edge_bridge_apply(struct edge_bridge *b,
                      const struct cloud_cmd *cmd,
                      struct uav_state *state,
                      uint64_t now_us)
{
    struct mavsim_frame f;

    if (!b || !cmd || !state)
        return -1;
    if (b->interval_us && now_us < b->next_due_us)
        return 0;

    b->frame_total++;
    memset(&f, 0, sizeof(f));
    f.magic = MAVSIM_MAGIC;
    f.seq = b->seq++;
    f.uav_id = (uint16_t)cmd->uav_id;
    f.vx = cmd->vx;
    f.vy = cmd->vy;
    f.vz = cmd->vz;
    f.yaw_rate = cmd->yaw_rate;
    f.crc = frame_crc(&f);

    if (f.magic != MAVSIM_MAGIC || f.crc != frame_crc(&f))
        return -1;
    b->frame_ok++;

    state->round_id = cmd->round_id;
    state->px += f.vx;
    state->py += f.vy;
    state->pz += f.vz;
    state->cmd_ts_us = cmd->cmd_ts_us;
    state->state_ts_us = now_us;
    if (state->battery_pct > 0)
        state->battery_pct -= 1u;

    if (b->interval_us)
        b->next_due_us = now_us + b->interval_us;
    else
        b->next_due_us = now_us;
    return 1;
}
