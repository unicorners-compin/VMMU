# PR 草稿：Runtime Replay 可观测性 Phase-1（opcode/session）

## 关联 Issue
- [issues/2026-03-03-runtime-replay-observability-phase1.md](/home/zyren/VMMU/issues/2026-03-03-runtime-replay-observability-phase1.md)

## 变更摘要
1. `runtime.h` 新增：
   - `FC_RUNTIME_OP_MAX`
   - `struct fc_runtime_stats`
   - `fc_runtime_get_stats(...)`
   - `fc_runtime_reset_stats()`
2. `runtime.c` 新增 replay 统计：
   - 全局 `req_total/replay_total/replay_by_opcode`
   - session 级 `replay_total`
   - 在 replay 判定路径记录统计。
3. `runtime_udp_server.c` 新增周期统计输出：
   - `runtime replay stats: req_total=... replay_total=... replay_write=... ...`
4. `scripts/run_vmmu_realnet_simulation.sh`：
   - 拉取容器内 server log 到主机 `/tmp`
   - 新增报告列：`replay_total/replay_write/replay_free/replay_max_sid/replay_max_count`
   - `run_case` 端口加入 `RUN_NONCE` 偏移，减少历史残留进程端口冲突。

## 测试证据
- 命令：
  - `cd /home/zyren/VMMU && PROFILES=harsh DURATION=2 RUNS_PER_CASE=1 ACK_WINDOW=16 PAYLOAD=262144 bash scripts/run_vmmu_realnet_simulation.sh`
- 报告：
  - [docs/dev/reports/2026-03-03_200839-realnet-sim.md](/home/zyren/VMMU/docs/dev/reports/2026-03-03_200839-realnet-sim.md)
- 关键现象：
  - `harsh/reliable`：`replay_total=4 replay_write=4`
  - `harsh/hybrid_no_repair`：`replay_total=8`
  - `harsh/hybrid_repair`：`replay_total=8`

## 风险与说明
- 当前为统计级可观测性，不提供 request 级 trace。
- `replay_total` 上升不必然代表语义错误，需要结合 `rc/throughput/retry` 联合判断。
- 顾问建议下一步补 `late replay/replay-cache-miss` 指标，定位潜在 correctness 风险。

## 回滚方案
- 回滚 `runtime.{h,c}` replay 统计相关改动。
- 回滚 `runtime_udp_server.c` 周期打印逻辑。
- 回滚脚本新增列与日志拉取逻辑，恢复原报告格式。
