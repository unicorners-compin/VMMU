# VMMU 原语扩展草案（v2）

## 1. 目标与原则

本草案用于当前软件验证阶段，并与后续 NIC/DPU 产品化方向保持一致。

目标：

- 保持数据面最短路径（`remote_write` 连续发送）
- 降低控制面轮询开销（减少高频 `remote_read(bitmap)`）
- 提供异常可恢复机制（防止长期内存泄漏）

原则：

- 保留现有四原语：`remote_malloc / remote_write / remote_read / remote_free`
- 仅新增最小必要原语：`remote_commit / remote_query / remote_abort`
- 不引入 TCP 风格逐包确认语义

## 2. 原语定义

### 2.1 `remote_commit`

用途：

- 发送端声明一个传输窗口（epoch）写入完成，触发收端进行阶段性确认/推进。

建议字段：

- `session_id`：会话标识
- `transfer_id`：传输任务标识（一次 `remote_malloc` 对应一个）
- `epoch_id`：窗口编号（单调递增）
- `end_chunk`：该窗口最后一个 chunk 编号
- `flags`：保留（如 final-epoch）

返回：

- `status`：`OK / EINVAL / ERANGE / EREPLAY / ECONFLICT`

### 2.2 `remote_query`

用途：

- 查询收端进度与健康信息，替代高频大块 bitmap 拉取。

建议字段：

- 请求：`session_id`、`transfer_id`
- 响应：
- `highest_contiguous_chunk`：最高连续完成 chunk
- `received_chunks`：累计已收 chunk 数
- `drop_hint`：丢包提示（估算或计数）
- `last_error`：最近错误码

返回：

- `status`：`OK / ENOTFOUND / EINVAL`

### 2.3 `remote_abort`

用途：

- 异常中止传输任务并触发收端回收资源。

建议字段：

- `session_id`
- `transfer_id`
- `reason`：中止原因（超时/业务取消/异常退出）

返回：

- `status`：`OK / ENOTFOUND / EALREADY_DONE`

## 3. 与现有四原语协同

典型流程（前期验证推荐）：

1. `remote_malloc`（仅一次）
2. 连续 `remote_write`（主数据面）
3. 每个窗口发送 `remote_commit`
4. 按需 `remote_query`（低频）
5. 完成后 `remote_free`（仅一次）
6. 异常时 `remote_abort`

`remote_read` 定位：

- 保留为调试/兜底原语
- 不作为主路径高频反馈机制

## 4. 状态机建议

状态：

- `ALLOCATED`
- `WRITING`
- `COMMITTED`（按 epoch 推进）
- `DONE`
- `FREE`
- `ABORTED`

迁移：

- `ALLOCATED -> WRITING -> COMMITTED -> DONE -> FREE`
- 任意状态可在异常时进入 `ABORTED -> FREE`

约束：

- `epoch_id` 必须单调递增
- `transfer_id` 在 `FREE/ABORT` 前不可复用
- `req_id` 必须在会话内全局单调，避免重放冲突

## 5. 落地顺序（建议）

第一阶段（当前）：

- 实现 `remote_commit` 与最小 `remote_query`
- bench 改为：单次 `malloc` + 多次 `write` + 最终 `free`

第二阶段：

- 增加 `remote_abort`
- 增加租约/TTL 自动回收

第三阶段（NIC 化前）：

- 固化窗口参数与统计指标
- 输出稳定性与故障恢复测试基线

