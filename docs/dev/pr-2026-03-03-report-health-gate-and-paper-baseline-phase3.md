# PR 草稿：报告健康门禁与论文口径基线（Phase-3）

## 关联 Issue
- [issues/2026-03-03-report-health-gate-and-paper-baseline-phase3.md](/home/zyren/VMMU/issues/2026-03-03-report-health-gate-and-paper-baseline-phase3.md)

## 变更摘要
1. `scripts/run_vmmu_realnet_simulation.sh`
   - 新增 `BASELINE_PROFILE`：默认 `paper_v1`
   - 新增 `apply_baseline_profile()`，固化论文参数
   - 新增 `row_health()`，输出 `PASS/WARN/FAIL`
   - 报告新增：
     - `baseline_profile`
     - `health_rule`
     - case级 `health` 列
     - `overall_health/fail_cases/warn_cases`
2. 新增文档：
   - [docs/dev/paper-benchmark-baseline-v1.md](/home/zyren/VMMU/docs/dev/paper-benchmark-baseline-v1.md)
3. 新增验证报告：
   - [docs/dev/reports/2026-03-03_202441-realnet-sim.md](/home/zyren/VMMU/docs/dev/reports/2026-03-03_202441-realnet-sim.md)

## 测试证据
- 命令：
  - `cd /home/zyren/VMMU && BASELINE_PROFILE=custom PROFILES=harsh DURATION=1 RUNS_PER_CASE=1 ACK_WINDOW=16 PAYLOAD=262144 bash scripts/run_vmmu_realnet_simulation.sh`
- 结果：
  - 报告包含 `baseline_profile: custom`
  - 三种 mode 均有 `health=PASS`
  - `overall_health=PASS`

## 风险与说明
- `paper_v1` 会覆盖调用参数，若需自由实验需显式设置 `BASELINE_PROFILE=custom`。
- 健康门禁是规则化摘要，不替代底层日志分析。

## 回滚方案
- 回滚脚本中 `BASELINE_PROFILE/apply_baseline_profile/row_health/overall_health` 相关改动。
- 删除新增文档。
