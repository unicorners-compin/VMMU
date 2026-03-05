# 证据索引（论文图表映射）

## 图/表建议映射

### 表1：系统语义约束
- 来源：
  - `spec.md`
  - `docs/dev/memory-model-v1.md`

### 表2：100 UAV 正确性与隔离
- 来源：
  - `scripts/test_100_region_correctness.sh`
  - `docs/dev/reports/2026-03-05_114253-100-region-correctness.md`
  - `docs/dev/reports/2026-03-05_115112-100-region-latency-throughput-baseline.md`

### 表3：fail-close 行为
- 来源：
  - `scripts/test_policy_daemon_failclose.sh`
  - `docs/dev/reports/2026-03-05_125833-failclose-v1-validation.md`
  - `docs/dev/reports/2026-03-05_130527-failclose-v2-auto-unfreeze.md`

### 表4：M0 语义防线注入
- 来源：
  - `scripts/test_m0_semantics_guards.sh`
  - `docs/dev/reports/2026-03-05_174520-m0-semantics-guards.md`
  - `docs/dev/pr-2026-03-05-m0-injection-tests-v1.md`

### 表5：能力边界（大包）
- 来源：
  - `docs/dev/reports/2026-03-05_165747-dpdk-vs-tcp-bulk-boundary.md`

### 表6：多基站接力可行性（扩展能力）
- 来源：
  - `scripts/run_multi_bs_handover_demo.sh`
  - `docs/dev/reports/2026-03-05_175554-multi-bs-handover-demo.md`
  - `scripts/run_multi_edge_handover_smoke.sh`
  - `docs/dev/reports/2026-03-05_180206-multi-edge-handover-smoke.md`

## 关键结论绑定
- C1：控制语义可行性（闭环可运行，100 UAV 正确性通过）
- C2：M0 防线有效（旧状态/重复序号不推进）
- C3：能力边界明确（当前语义路径不用于大容量数据面）

## 引用建议
每个图表都附：
- 命令
- 日期
- 报告路径
- commit hash
