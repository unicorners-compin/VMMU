# PR: 云-边最小语义防线（M0）落地 v1

日期：2026-03-05  
分支：`develop`（待合入）  
状态：Implemented + Local Build Verified

## 1. 背景

当前阶段目标是科研可落地，不引入复杂全局一致性协议。  
但为避免控制命令重复执行与旧状态误推进，需要最小语义防线：

1. `control/state` 分区写读职责固定。  
2. `cmd_seq` 防重复。  
3. `state_tick` 新鲜度判定。

## 2. 本次改动

### 2.1 代码改动

文件：`flowcore_l2fwd_optimize_v3/vmmu_ros2_bridge.c`

- 在 `bridge_uav_slot_t` 增加最小语义缓存字段：
  - `last_state_tick`
  - `last_cmd_seq`
  - `last_cmd_valid`
  - `last_cmd`
- 在 `vmmu_ros2_bridge_step(..., remote dpdk mode)` 增加两段逻辑：
  1. **state stale guard**：若 `round_id <= last_state_tick`，不再写入旧状态；优先返回上次有效命令。
  2. **cmd dedup guard**：将 `cmd.round_id` 作为 `cmd_seq`；若 `cmd_seq <= last_cmd_seq`，复用上次有效命令，避免重复执行。
- 增加 `cmd.uav_id` 一致性检查，防止跨 UAV 命令污染。

说明：本次不引入新字段到线协议，复用现有 `round_id` 作为最小序号/时钟，确保与现有 map 与内存布局兼容。

### 2.2 文档改动

1. `docs/dev/memory-model-v1.md`
- 明确：
  - `uav_state.round_id` 兼作 `state_tick`（单调）。
  - `uav_decision.round_id` 兼作 `cmd_seq`（单调）。
- 新增 `5.1 最小补充机制（M0）`：
  - 分区写读职责
  - 防重复规则
  - 新鲜度规则

2. `spec.md`
- 在 `6.2` 后新增 `6.2.1 最小语义防线（M0，必须）`，将三条机制提升为 MUST 级约束。

## 3. 验证方式

### 3.1 编译验证

```bash
cd /home/zyren/VMMU/flowcore_l2fwd_optimize_v3
make libvmmu_ros2_bridge.so -j4
```

预期：构建成功，无新增编译错误。

### 3.2 语义回归建议（后续）

1. 正常闭环：状态 tick 单调递增，命令持续更新。  
2. 注入重复命令：验证 edge 不重复执行。  
3. 注入旧状态：验证云端不把旧状态推进为新一轮决策输入。  

## 4. 影响评估

- 不改变现有 map 格式与 region 分配流程。  
- 不引入新协议字段，不影响当前 `cloud_edge_region_bootstrap` 兼容性。  
- 在 edge 执行侧增加保守防线，优先保证控制语义稳定性。  

