# Issue: Runtime Late Replay 指标（Phase-2）

## 背景
Phase-1 已有 replay 总量与 opcode/session 维度，但仍无法区分：
- 普通重复请求（窗口内重复）；
- 超窗口重放（late replay，潜在一致性风险更高）。

## 目标
1. 新增 `late replay` 指标，不改协议格式。
2. 保持现有行为不变，仅增强可观测性。
3. 将 `late replay` 纳入仿真报告，支持后续风险阈值化。

## 方案
- 在 runtime anti-replay 判定中：
  - `back >= FC_RUNTIME_REQ_WINDOW` 计为 `late replay`。
  - 其他 replay 保持原统计。
- 新增统计字段：
  - `replay_late_total`
  - `replay_late_by_opcode[]`
- `runtime_udp_server` 日志新增：
  - `replay_late_total`
  - `replay_late_write`
- 仿真报告新增列：
  - `replay_late_total`
  - `replay_late_write`

## 验收标准
1. 报告包含新增两列。
2. 与 phase-1 指标兼容，不破坏原脚本流程。
3. `harsh` 场景可稳定产出完整 replay/late-replay 统计行。

## 当前结果
- 新报告已落盘并包含新列：
  - `docs/dev/reports/2026-03-03_201640-realnet-sim.md`
- 本轮 `late replay` 为 0（说明当前退化参数下主要为窗口内重复）。

## 下一步
- 增加 `late replay` 告警阈值（例如 `late_replay_total > 0` 标红）。
- 再做更强退化配置扫描，主动触发 late replay，形成风险基线。
