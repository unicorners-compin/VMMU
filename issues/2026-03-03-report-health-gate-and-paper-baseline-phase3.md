# Issue: 报告健康门禁 + 论文口径基线（Phase-3）

## 背景
当前报告字段较多，阅读成本高；同时实验参数口径可能漂移，不利于论文复现与横向对比。

## 目标
1. 增加报告级“红绿灯”健康结论，快速判断语义状态。
2. 固化 `paper_v1` 口径参数，默认跑统一配置。
3. 保留 `custom` 模式，允许临时探索。

## 方案
- `scripts/run_vmmu_realnet_simulation.sh`：
  - 新增 `BASELINE_PROFILE`（默认 `paper_v1`）
  - `paper_v1` 自动固定关键参数（payload/duration/ack/runs 等）
  - 表格新增 `health` 列（PASS/WARN/FAIL）
  - 报告新增 `overall_health/fail_cases/warn_cases`
- `docs/dev/paper-benchmark-baseline-v1.md`：
  - 明确 `paper_v1` 参数与健康判定规则。

## 验收标准
1. 报告出现 `baseline_profile` 与 `overall_health`。
2. 每个 case 有 `health` 列。
3. `BASELINE_PROFILE=custom` 时允许按调用参数运行。

## 当前结果
- 验证报告：
  - `docs/dev/reports/2026-03-03_202441-realnet-sim.md`
- 已包含：
  - `baseline_profile: custom`
  - `health` 列
  - `overall_health: PASS`

## 下一步
- 在 `paper_v1` 路径做固定日报，累计趋势图（health/replay/late-replay）。
