# PR 草稿：release/v0.3.0 版本冻结

## 关联 Issue
- [issues/2026-03-03-release-v0.3.0.md](/home/zyren/VMMU/issues/2026-03-03-release-v0.3.0.md)

## 版本号
- `v0.3.0`

## 变更摘要（相对早期基线）
1. 语义修复：`WRITE/FREE` 的 replay 幂等处理。
2. 可观测性：replay/late-replay 按 opcode + session 统计。
3. 实验框架：健康门禁 + `paper_v1` 参数固定。

## 发布证据
- [paper-v1报告](/home/zyren/VMMU/docs/dev/reports/2026-03-03_205041-realnet-sim.md)
  - `overall_health=PASS`
  - 12 个 case 全部 `rc=0` 且 `ok_runs=3/3`

## 风险说明
- 当前 fastproto/quic 默认关闭（报告中为 skipped/no-quic-binary）。
- release 聚焦语义正确性与可复现，不包含 WAN 吞吐优化本体。

## 回滚方案
- 若 release 校验失败，回退到 tag 前一提交并重新切 release 分支。
