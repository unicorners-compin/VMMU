# Issue: Runtime Replay 可观测性 Phase-1（按 opcode/session）

## 背景
`EREPLAY` 已在客户端对 `WRITE/FREE` 做了幂等容错，但当前缺少服务端可观测性，难以判断：
- replay 主要发生在哪些 opcode；
- 是否集中在少量 session；
- 在退化链路下 replay 规模是否异常增长。

## 目标
1. 在不改协议格式前提下，为 runtime 增加 replay 统计快照能力。
2. 在 `runtime_udp_server` 周期输出 replay 指标，支持离线日志分析。
3. 在仿真报告中纳入 replay 列，形成稳定对比基线。

## 方案
- `runtime` 层新增 `fc_runtime_stats` 与 API：
  - `fc_runtime_get_stats(...)`
  - `fc_runtime_reset_stats()`
- 统计维度：
  - `req_total`
  - `replay_total`
  - `replay_by_opcode[WRITE/FREE/COMMIT/QUERY...]`
  - `session_with_replay`
  - `max_replay_session_id/max_replay_session_count`
- `runtime_udp_server` 每秒打印：`runtime replay stats: ...`
- `run_vmmu_realnet_simulation.sh` 采集并写入报告列：
  - `replay_total/replay_write/replay_free/replay_max_sid/replay_max_count`

## 验收标准
1. `metro/harsh` 报告可看到新增 replay 列。
2. `harsh` 下至少出现一组非零 replay 计数。
3. 不影响原有 `rc/throughput` 输出结构与脚本执行成功率。

## 风险
- 指标为“快照统计”，不包含单请求追踪。
- 仍不能区分“可接受 replay”与“晚到 replay 风险”。

## 下一步（顾问建议）
- 增加 `late replay / replay-cache-miss` 指标，识别窗口过小或时延过大的 correctness 风险。
