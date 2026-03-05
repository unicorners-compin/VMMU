# Fail-Close V1 状态机验证报告（纯 DPDK）

日期：2026-03-05 12:58:33

## 目标
验证“连续失败 N 次后冻结 UAV 下发”的最小 fail-close 机制是否可用，并保持主链路正确性与性能基线。

## 实施内容
- 在 `cloud_vmmu_batch_api.c` 新增操作：
  - `bench-cmd-rw-failclose <uav_list|all> <iterations> <round_base> <fail_threshold>`
- 状态机：
  - `ACTIVE -> FROZEN` 条件：同一 UAV 连续失败次数 `>= fail_threshold`
  - `FROZEN` 行为：停止该 UAV 后续下发（统计 `skipped_frozen`）
- 注入开关（仅测试）：
  - `FAILCLOSE_INJECT_UAV_ID`
  - `FAILCLOSE_INJECT_FROM_ITER`

## 实测命令
```bash
BENCH_ITER=3 FAILCLOSE_ITER=5 bash /home/zyren/VMMU/scripts/test_100_region_correctness.sh
```

## 关键结果
- 常规基准：
  - `BENCH_SUMMARY ... pair_ok=300 pair_err=0 ... op_per_sec=111.955`
- fail-close 演练：
  - `FAILCLOSE_EVENT freeze uav=17 ... consec_fail=3 iter=3`
  - `FAILCLOSE_SUMMARY ... pair_ok=496 pair_err=3 frozen_uav=1 freeze_events=1 skipped_frozen=1 ...`
- 全流程：`[test100] PASS`

## 结论
- Fail-Close V1 已在真实环境可复现触发，且冻结后会停止该 UAV 后续下发。
- 机制触发不影响其余 UAV 流程，主链路仍可通过完整脚本验收。
- 当前为 V1（仅冻结，不含自动解冻策略）；后续可补“探测恢复/人工解冻”策略。
