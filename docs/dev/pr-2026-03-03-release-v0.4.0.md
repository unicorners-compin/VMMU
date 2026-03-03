# VMMU Release v0.4.0

发布日期：2026-03-03  
发布类型：Minor（能力扩展，不破坏 v0.3.0 语义）

## 1. 发布目标

本版本聚焦“云端直接通过 VMMU 系列函数操作多 UAV”主线能力，完成从接口约定到可执行测试床的闭环：

- 接口/语义冻结（可追踪）
- 多 UAV 协同能力验证（可量化）
- 云端直控控制循环（可运行）
- edge 协议转换模拟（可扩展到真实 MAVLink）

## 2. 关键增量

### 2.1 API 与内存模型约定

- `docs/dev/api-contract-v1.md`
- `docs/dev/memory-model-v1.md`

明确了：

- 多 UAV region 角色分工（state/decision/global）
- `store + commit + wait` 的可见性语义
- round 轮次语义与冲突指标口径

### 2.2 多 UAV 协同测试床

- 程序：`flowcore_l2fwd_optimize_v3/msmp_multi_uav_demo.c`
- 脚本：`scripts/run_multi_uav_coord_demo.sh`
- 入口：`make multi-uav-demo`

能力：

- 多 UAV 状态读写
- 调度冲突消解
- 时延/吞吐/冲突率量化

### 2.3 云端直控模板（仅 VMMU 函数）

- 程序：`flowcore_l2fwd_optimize_v3/cloud_direct_vmmu_control_demo.c`
- 脚本：`scripts/run_cloud_direct_vmmu_demo.sh`
- 入口：`make cloud-direct-vmmu-demo`

能力：

- 云端对多 UAV 执行 `load/store/commit/wait` 控制循环
- 输出控制时延与提交成功率

### 2.4 云-边-机模拟闭环（MAVLink-sim）

- 程序：`flowcore_l2fwd_optimize_v3/cloud_edge_mavsim_demo.c`
- 脚本：`scripts/run_cloud_edge_mavsim_demo.sh`
- 入口：`make cloud-edge-mavsim-demo`

能力：

- 云端写命令 -> edge 编解码协议帧 -> UAV 状态回写 -> 云端回读验证
- 输出端到端时延与帧成功率

## 3. 本次核心提交

- `26db2d3` `feat(gate): add executable api-contract-v1 acceptance gate`
- `ecb39cb` `feat(msmp): add multi-uav coordination capability testbed and gate`
- `5155998` `docs(model): freeze multi-uav memory model v1 contract`
- `0ada8bd` `feat(cloud): add direct vmmu multi-uav control loop demo`
- `10c3b3d` `feat(edge): add cloud-edge mavlink-sim control loop demo`

## 4. 真实验证摘要

### 4.1 云端直控

- 命令：`make cloud-direct-vmmu-demo`
- 样例：`UAVS=16 ROUNDS=300`
- 结果：
  - `commit_success_rate=100.0000%`
  - `control_latency_avg_us=6.96`
  - `control_latency_max_us=63`

### 4.2 云-边-机协议模拟

- 命令：`make cloud-edge-mavsim-demo`
- 样例：`UAVS=16 ROUNDS=300`
- 结果：
  - `cmd_success_rate=100.0000%`
  - `mavsim_frame_ok_rate=100.0000%`
  - `e2e_latency_p99_us=139`

## 5. 兼容性说明

- 不修改 `v0.3.0` 已冻结的基础协议常量与 opcode 编号。
- 新增能力以新程序/新脚本形式引入，默认不影响旧入口。

## 6. 后续建议

1. 将 `MAVLink-sim` 帧结构逐步对齐真实 ROS2+PX4 消息字段。  
2. 接入 Docker/OVS 网络扰动，输出退化曲线（时延/成功率）。  
3. 引入多 profile 规模门禁（8/16/32 UAV）形成发布前验证矩阵。
