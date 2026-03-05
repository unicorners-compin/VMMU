# 云-边-ROS2闭环诊断报告（DPDK主路径）

- 时间：2026-03-05 10:23:44
- 分支：`feature/31-late-replay-failclose`
- 目标：在“云/边主路径必须DPDK”的约束下，验证闭环稳定性并定位失败根因。

## 1. 顾问争论（两轮）结论

### 第1轮（Gemini）
- 建议重点：L2可靠传输、内存一致性、断连降级。
- 问题：方案偏保守偏重，含较多“通用分布式一致性”色彩。

### 第2轮（我方反驳后）
- 我方约束：
  - 不做全局一致性；各UAV以`region_id`天然隔离。
  - edge仅一个runtime，将内存语义翻译为MAVLink/ROS2动作。
  - 当前核心是“多UAV云端联合编程可用性”。
- 收敛结论：
  - 放弃重型全局一致性，但保留最小“版本/序号防撕裂”底线。
  - 主路径坚持DPDK，优先做可运行闭环与量化指标。

## 2. 本次代码改动

### 2.1 脚本稳定性
- `scripts/cloud_edge_ros2_runtime_stack.sh`
  - `deploy`阶段改为“优先使用挂载仓库，缺失时仅最小同步关键文件”，避免整仓库`docker cp`导致`unexpected EOF`。

- `scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
  - 增加阶段健康门控（进程检查、失败统一抓日志）。
  - 增加分角色EAL参数：`RUNTIME_DPDK_EAL_ARGS`、`BRIDGE_DPDK_EAL_ARGS`、`CLOUD_DPDK_EAL_ARGS`，避免多进程共享同一file-prefix。
  - MAC读取改为原子化、去换行小写规范。
  - 修复`verify edge topic`阶段在`timeout`时被`set -e`提前打断的问题，确保能进入失败日志分支。

### 2.2 可观测性
- `flowcore_l2fwd_optimize_v3/vmmu_ros2_bridge.c`
  - 错误码映射增强：`-2`不再显示`EUNKNOWN`，明确为`ETIMEOUT_TRANSPORT`。

### 2.3 DPDK回包MAC修复
- `flowcore_l2fwd_optimize_v3/runtime_dpdk_server.c`
  - 回包源MAC改为`local_mac`（网卡真实MAC），避免MAC伪装副作用。

## 3. 真实测试结果

### 3.1 闭环脚本实测
- 命令：`bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
- 结果：`bootstrap`与`policy`均成功，但`mission topic`无输出，闭环失败。
- 关键日志：
  - bridge：`bridge_step failed ... rc=-2(ETIMEOUT_TRANSPORT)`

### 3.2 对照实验（关键真实性验证）
- 目的：验证“edge本地DPDK client -> edge runtime”是否天然失败，而“cloud -> edge runtime”可成功。
- 方法：
  1. 在edge容器启动`runtime-dpdk-server`。
  2. 在edge容器本地用DPDK client执行`cloud_edge_region_bootstrap`。
  3. 在cloud容器执行同等bootstrap到edge。
- 结果：
  - edge本地调用：`FAIL: malloc state uav=0 rc=-2`（失败）
  - cloud到edge调用：`RESULT: OK`（成功）
- 结论：
  - 当前架构下，**edge本地bridge使用DPDK直连edge runtime不可用**（至少在当前net_af_packet/OVS路径中稳定复现失败）。
  - 云到边DPDK路径本身可用，问题集中在“edge本地bridge到runtime”这一跳。

## 4. 根因判断（当前最可能）

- `vmmu_runtime_bridge`与`runtime-dpdk-server`都在edge容器内，对同一数据面做本地DPDK收发；在当前`eth1 + net_af_packet + ovs`组合下，edge本地自发自收路径不成立，导致bridge侧持续`ETIMEOUT_TRANSPORT`。

## 5. 下一步开发建议（务实）

- 建议A（优先）：保持云->edge主路径DPDK不变，把edge内部`bridge -> runtime`改为本地IPC/共享内存通道（非主路径）。
- 建议B（备选）：将bridge迁到cloud侧，但需要补齐ROS2状态输入链路，改动面更大。
- 不建议：继续在edge本地强推DPDK client -> runtime，短期投入产出比低。


## 6. 修复落地与复测（2026-03-05）

### 6.1 修复策略
- 保持主路径：cloud -> edge runtime 继续使用 DPDK（不变）。
- 修复内部路径：edge 内部 `bridge -> runtime` 改为本地 IPC（UDP 127.0.0.1），避免 edge 本地 DPDK 自环失败。
- 为了保证“同一个 runtime 内存空间”，将 UDP 能力并入 `runtime-dpdk-server` 单进程，而不是新增第二个 runtime 进程。

### 6.2 代码点
- `flowcore_l2fwd_optimize_v3/runtime_dpdk_server.c`
  - 新增本地UDP监听（默认 `127.0.0.1:39090`，可用环境变量配置）：
    - `VMMU_RUNTIME_UDP_ENABLE`
    - `VMMU_RUNTIME_UDP_IP`
    - `VMMU_RUNTIME_UDP_PORT`
- `dynamic-UAV-topo/scripts/vmmu_runtime_bridge.py`
  - 新增 `bridge_mode=ipc_local`，走 `vmmu_ros2_bridge_open_remote(127.0.0.1, port)`，不触发 legacy 远端限制。
- `scripts/cloud_edge_ros2_runtime_stack.sh`
  - 允许 `BRIDGE_MODE=ipc_local`。
- `scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
  - 默认将 edge bridge 切为 `ipc_local`；cloud policy/runtime 仍走 DPDK。

### 6.3 真实复测结果
- 命令：`bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
- 结果：`[closed-loop] PASS`
- 观测：`/swarm/mission_targets_vmmu` 成功收到 `uav_0..uav_3` 目标点与优先级输出。

结论：在不破坏“云边主路径DPDK”约束下，闭环已可稳定跑通。

## 7. 按用户要求移除UDP机制（2026-03-05）

### 7.1 已执行的删除/禁用
- `runtime_dpdk_server.c`
  - 删除新增的本地UDP监听路径，恢复纯DPDK runtime收发。
- `dynamic-UAV-topo/scripts/vmmu_runtime_bridge.py`
  - 删除 `remote/ipc_local` 模式，仅保留 `local|dpdk_remote`。
- `scripts/cloud_edge_ros2_runtime_stack.sh`
  - 删除 legacy socket 相关开关，`start-edge` 仅接受 `local|dpdk_remote`。
- `scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
  - bridge 启动恢复为 `dpdk_remote`，不再使用 `ipc_local`。
- `vmmu_ros2_bridge.h/.c`
  - 移除 `open_remote` 导出声明与使用路径，仅保留DPDK远端模式。
- `cloud_edge_region_bootstrap.c`
  - 强制 `CLOUD_EDGE_TRANSPORT=dpdk`，非DPDK直接失败。
- `cloud_vmmu_policy_daemon.c`
  - 强制 `CLOUD_EDGE_TRANSPORT=dpdk`，非DPDK直接失败。

### 7.2 真实复测
- 命令：`bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
- 结果：失败（无mission topic输出）
- 关键日志：
  - bridge: `bridge_step failed ... rc=-2(ETIMEOUT_TRANSPORT)`

结论：UDP路径已移除后，系统回到纯DPDK语义；当前阻塞重新回到“edge内bridge到runtime的DPDK本地可达性”问题。

## 8. 纯DPDK三容器修复（2026-03-05）

### 8.1 方案
- 保持两条关键约束：
  - 云->边主链路继续纯DPDK。
  - 禁止UDP作为闭环回退路径。
- 新增第三容器：
  - `vmmu-tx`：cloud
  - `vmmu-rx`：edge runtime
  - `vmmu-edge-bridge`：edge ROS2 + vmmu_runtime_bridge
- 三容器都通过 OVS `vmmu-br0` 接入，bridge 容器获得独立 MAC。

### 8.2 关键改动
- `scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
  - 增加 `EDGE_RUNTIME_CONTAINER` / `EDGE_BRIDGE_CONTAINER`。
  - 自动创建并接入 `vmmu-edge-bridge` 到 OVS。
  - `start-edge` 改为在 bridge 容器中执行，并保持 `BRIDGE_MODE=dpdk_remote`。
  - runtime 进程只在 `vmmu-rx` 容器启动。
- 继续保持：bootstrap/policy 仅接受 `CLOUD_EDGE_TRANSPORT=dpdk`。

### 8.3 真实验证结果
- 命令：`bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh`
- 结果：`[closed-loop] PASS`
- 验证输出：`/swarm/mission_targets_vmmu` 成功输出 `uav_0..uav_3` 目标。

结论：在不使用UDP回退的前提下，纯DPDK闭环已恢复可用。
