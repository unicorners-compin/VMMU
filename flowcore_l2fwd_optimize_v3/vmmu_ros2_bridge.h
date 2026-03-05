#ifndef __VMMU_ROS2_BRIDGE_H__
#define __VMMU_ROS2_BRIDGE_H__

#include <stdint.h>

int vmmu_ros2_bridge_open(uint32_t max_uav, uint16_t ack_window, uint32_t timeout_ms);
int vmmu_ros2_bridge_open_dpdk(uint32_t max_uav, uint32_t timeout_ms, uint16_t session_id);
int vmmu_ros2_bridge_load_map(const char *map_path);
void vmmu_ros2_bridge_close(void);

int vmmu_ros2_bridge_step(uint32_t uav_id,
                          uint32_t round_id,
                          double lat,
                          double lon,
                          double alt,
                          double vx,
                          double vy,
                          double vz,
                          float battery,
                          double *out_lat,
                          double *out_lon,
                          double *out_alt,
                          float *out_priority);

const char *vmmu_ros2_bridge_errstr(int rc);

#endif
