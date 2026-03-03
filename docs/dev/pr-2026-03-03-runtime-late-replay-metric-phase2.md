# PR 草稿：新增 Late Replay 指标并接入报告（Phase-2）

## 关联 Issue
- [issues/2026-03-03-runtime-late-replay-metric-phase2.md](/home/zyren/VMMU/issues/2026-03-03-runtime-late-replay-metric-phase2.md)

## 变更摘要
1. `runtime.h/runtime.c`
   - `fc_runtime_stats` 增加：
     - `replay_late_total`
     - `replay_late_by_opcode[]`
   - anti-replay 判定中将 `back >= FC_RUNTIME_REQ_WINDOW` 记为 late replay。
2. `runtime_udp_server.c`
   - `runtime replay stats` 日志新增：
     - `replay_late_total`
     - `replay_late_write`
3. `scripts/run_vmmu_realnet_simulation.sh`
   - 新增报告列：
     - `replay_late_total`
     - `replay_late_write`
   - 保持原列向后兼容。

## 测试证据
- 命令：
  - `cd /home/zyren/VMMU && PROFILES=harsh DURATION=2 RUNS_PER_CASE=1 ACK_WINDOW=16 PAYLOAD=262144 bash scripts/run_vmmu_realnet_simulation.sh`
- 报告：
  - [docs/dev/reports/2026-03-03_201640-realnet-sim.md](/home/zyren/VMMU/docs/dev/reports/2026-03-03_201640-realnet-sim.md)
- 结果：
  - 报告已包含 `replay_late_total/replay_late_write` 两列。
  - 本轮晚到重放计数为 0，表明当前 replay 主要为窗口内重复。

## 风险与说明
- 该 PR 仅增加可观测性，不改变协议/语义。
- `late replay=0` 并不表示无风险，只表示当前测试参数未触发超窗口重放。

## 回滚方案
- 回滚 `runtime.h/runtime.c` 新增 late replay 字段与计数。
- 回滚 `runtime_udp_server.c` 日志字段。
- 回滚脚本新增列解析。
