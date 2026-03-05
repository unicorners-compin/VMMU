# VMMU 多 UAV 内存模型约定 v1

日期：2026-03-03  
状态：Frozen-v1（向后兼容扩展允许，破坏性变更需升 v2）

## 1. 目标与范围

本约定用于统一“多 UAV 通过 edge 内存协同编程”的内存语义，覆盖：

- UAV 状态上报（UAV -> Edge）
- 调度决策下发（Edge -> UAV）
- 轮次（round）级协同闭环

不覆盖：

- 分布式一致性协议（Raft/Paxos 等）
- 跨数据中心复制
- 强事务隔离

## 2. 核心角色

- `UAV Runtime`：每架 UAV 的执行体，负责写状态、读决策。
- `Edge Scheduler`：调度算法执行体，负责读状态、写决策。
- `VMMU Runtime`：内存读写与提交语义承载层。

## 3. Region 类型约定

采用“逻辑命名 + 独立 region”模式，避免跨 UAV 地址混用。

1. `UAV_STATE_REGION[i]`
- 所有者：UAV_i
- 写者：仅 UAV_i
- 读者：Edge Scheduler
- 用途：上报该 UAV 当前状态

2. `UAV_DECISION_REGION[i]`
- 所有者：Edge Scheduler
- 写者：仅 Edge Scheduler
- 读者：UAV_i
- 用途：下发给该 UAV 的决策结果

3. `EDGE_GLOBAL_REGION`（可选）
- 写者：Edge Scheduler（主），UAV（可选只读回执）
- 读者：全部 UAV、Edge Scheduler
- 用途：全局参数、任务公告、策略版本号

约束：
- v1 禁止多个 UAV 直接写同一个 `UAV_STATE_REGION`。
- v1 禁止多个写者并发写同一个 `UAV_DECISION_REGION`。

## 4. 数据结构约定（v1）

建议字段（与当前 demo 一致）：

- `uav_state`：
  - `uav_id`
  - `round_id`（兼作 `state_tick`，必须单调递增）
  - `proposed_cell`
  - `battery_pct`
  - `ts_us`

- `uav_decision`：
  - `uav_id`
  - `round_id`（兼作 `cmd_seq`，必须单调递增）
  - `assigned_cell`
  - `valid`

字段可扩展，但不得改变已存在字段语义。

## 5. 读写与可见性语义

单次写入的标准流程：

1. `vmmu_store(ptr, ...)`
2. `vmmu_commit(ptr, &tok)`
3. `vmmu_wait(ptr, &tok, timeout_ms)`

语义定义：

- 仅 `store`：不保证其他角色可见。
- `commit + wait` 成功：视为该轮写入“对协同流程可见”。
- 若 `wait` 超时：该轮写入视为失败，不进入本轮决策依据。

## 5.1 最小补充机制（M0，当前主线）

在不引入复杂一致性协议前，强制执行以下三条：

1. `control/state` 分区
- `UAV_STATE_REGION[i]`：仅 edge runtime 写，云端只读。
- `UAV_DECISION_REGION[i]`：仅云端控制器写，edge runtime 只读。

2. 最小防重复
- edge runtime 执行命令前，必须校验 `cmd_seq(=round_id)`。
- 仅当 `cmd_seq > last_cmd_seq` 才执行；旧值/重复值不得重复执行。

3. 状态新鲜度
- 云端决策前必须校验 `state_tick(=round_id)` 单调更新。
- 若 `state_tick` 未前进，云端不得把该状态作为“本轮新状态”推进调度。

## 6. 轮次（Round）语义

定义 `round_id` 为协同离散时间。

每轮推荐顺序：

1. UAV_i 写 `UAV_STATE_REGION[i]`（提交成功后进入候选）
2. Edge 读取全部 state（同一轮 `round_id`）
3. Edge 写 `UAV_DECISION_REGION[i]`
4. UAV_i 读取自身 decision，校验 `round_id` 一致后执行

处理规则：

- 读取到旧轮次 decision：丢弃并重试读取。
- 读取到未来轮次 decision：记为异常数据，进入告警计数。

## 7. 冲突与决策语义

本模型允许“提案冲突”，不允许“最终决策冲突”。

- `raw_conflict`：多个 UAV 在同轮提案同目标资源（如同 cell）。
- `final_conflict`：调度后仍有多个 UAV 被分配到同一目标资源。

v1 目标：

- `raw_conflict_rate` 可大于 0（真实场景常见）
- `final_conflict_rate` 必须接近 0（由调度算法消解）

## 8. 失败与重放语义

参考 API contract v1：

- `WRITE/FREE` 对 `EREPLAY/ELATE_REPLAY` 可按幂等成功处理。
- 其他操作不默认吞并重放错误。

工程规则：

- 同一 `(uav_id, round_id)` 的重复 state 写入视为幂等覆盖。
- Edge 只采用“当前轮最后一次成功提交”的 state 快照。

## 9. 指标口径（统一）

- `decision_success_rate`：成功读到合法 decision 的比例。
- `raw_conflict_rate`：提案冲突数 / 总提案数。
- `final_conflict_rate`：最终冲突数 / 总决策数。
- `avg_loop_us`、`p99_loop_us`：单轮闭环时延统计。
- `throughput_ops_per_sec`：总闭环操作吞吐。

## 10. 与现有实现的映射

- 程序：
  - `flowcore_l2fwd_optimize_v3/msmp_multi_uav_demo.c`
- 一键脚本：
  - `scripts/run_multi_uav_coord_demo.sh`
- 门禁入口：
  - `make multi-uav-demo`

## 11. 变更流程

- 修改语义：先改本文档，再改代码，再补回归。
- 破坏性变更：新建 `memory-model-v2.md`，不得直接覆盖 v1 语义。

## 12. 多基站接力（扩展语义，v1-compatible）

在不引入全局一致性协议前提下，支持“多基站接力遥控”的最小模型：

1. `writer_lease`（逻辑租约）
- 字段：`active_writer_id`、`lease_epoch`、`lease_valid`。
- 仅当前 `active_writer_id` 对应基站允许写 `UAV_DECISION_REGION[i]`。

2. 命令写入约束
- 命令至少携带：`writer_id`、`lease_epoch`、`cmd_seq`。
- 接收侧仅接受：
  - `writer_id == active_writer_id`
  - `lease_epoch` 不落后于当前租约
  - 同一 `lease_epoch` 内 `cmd_seq` 单调递增

3. 接力切换规则
- 从基站 A 切换到基站 B 时，必须先提升 `lease_epoch` 并更新 `active_writer_id`。
- 切换后，A 的后续写入必须被拒绝；B 的新写入生效。

说明：
- 该模型是 `V1` 兼容扩展，不改变已有 `state/cmd` 分区约束。
- 当前仓库可运行验证入口：
  - `bash scripts/run_multi_bs_handover_demo.sh`
