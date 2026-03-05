# ROS2 + PX4 闭环联调报告（本机迁移环境）

日期：2026-03-05 13:46:27

## 背景
你已将 ROS2+PX4 仿真环境迁移到当前服务器。目标是验证：
- 云端 policy（VMMU）
- edge runtime（DPDK）
- edge bridge（ROS2）
- PX4 SITL
形成真实闭环。

## 问题与修复
### 问题1：桥接进程与云端 policy 共用同一 session，触发 replay 冲突
- 现象：`vmmu_runtime_bridge` 持续 `EREPLAY`，`targets: []`
- 根因：两个客户端并发访问同一 region 时共用 replay 会话窗口
- 修复：在闭环脚本中为 bridge 构造“会话偏移 map”（同 region，不同 session）
  - `MAP_PATH`：给云端 policy
  - `BRIDGE_MAP_PATH`：给 edge bridge（session 偏移）

### 问题2：此前默认是 `sleep 1000`，不是 PX4 真仿真
- 修复：`cloud_edge_ros2_runtime_stack.sh` 支持 `SWARM_COMMAND_TEMPLATE`
- 闭环脚本新增 PX4 进程断言：当模板包含 `px4_sitl_default/bin/px4` 时，必须检测到 px4 进程。

## 关键改动
- `flowcore_l2fwd_optimize_v3/vmmu_ros2_bridge.c`
  - remote 模式按 slot session 切换（`set_session`）
- `scripts/cloud_edge_ros2_runtime_stack.sh`
  - 新增 `SWARM_COMMAND_TEMPLATE`
- `scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
  - 传递 `INSTANCE_COUNT=UAVS`
  - 新增 `BRIDGE_MAP_PATH` 与 `BRIDGE_SESSION_OFFSET`
  - 新增 bridge map 生成逻辑
  - 新增 PX4 进程断言

## 实测命令（真实 PX4）
```bash
SWARM_COMMAND_TEMPLATE='cd /home/zyren/dynamic-UAV-topo/third_party/PX4-Autopilot && PX4_SIM_MODEL=none ./build/px4_sitl_default/bin/px4 -i {index} -d ./build/px4_sitl_default/etc' \
UAVS=2 POLICY_LOOPS=20 POLICY_INTERVAL_MS=100 \
bash /home/zyren/VMMU/scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh
```

## 结果
- 输出 `targets` 非空（`uav_0/uav_1`）
- 闭环脚本最终 `PASS`
- 不再出现此前的持续 replay 导致的空目标输出

## 结论
本机迁移的 ROS2+PX4 环境已与 VMMU 云边链路打通，且为真实 PX4 进程参与的闭环。
