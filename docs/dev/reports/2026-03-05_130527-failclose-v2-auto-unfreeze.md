# Fail-Close V2（自动解冻）实测报告

日期：2026-03-05 13:05:27

## 本次目标
在 V1“连续失败冻结”的基础上，增加 V2“周期探测自动解冻”能力：
- 故障持续时：冻结并停止该 UAV 下发；
- 故障解除后：通过探测自动解冻，恢复下发。

## 代码变更
- `cloud_vmmu_batch_api.c`
  - 新增 fail-close 自动解冻参数：
    - `FAILCLOSE_PROBE_INTERVAL`
    - `FAILCLOSE_UNFREEZE_SUCCESSES`
    - `FAILCLOSE_INJECT_UNTIL_ITER`（故障注入截止轮次）
  - 新增事件输出：
    - `FAILCLOSE_EVENT freeze ...`
    - `FAILCLOSE_EVENT unfreeze ...`
  - 新增统计：
    - `unfreeze_events`
    - `probe_attempts`
    - `probe_ok`
- `scripts/test_100_region_correctness.sh`
  - fail-close 演练阶段加入自动解冻参数与校验：
    - 必须同时出现 `freeze` 与 `unfreeze`。

## 实测命令
```bash
BENCH_ITER=2 FAILCLOSE_ITER=8 FAILCLOSE_THRESHOLD=2 \
FAILCLOSE_INJECT_FROM_ITER=1 FAILCLOSE_INJECT_UNTIL_ITER=3 \
FAILCLOSE_PROBE_INTERVAL=1 FAILCLOSE_UNFREEZE_SUCCESSES=1 \
bash /home/zyren/VMMU/scripts/test_100_region_correctness.sh
```

## 关键输出
- `FAILCLOSE_EVENT freeze uav=17 ... iter=2`
- `FAILCLOSE_EVENT unfreeze uav=17 ... iter=4`
- `FAILCLOSE_SUMMARY ... freeze_events=1 unfreeze_events=1 probe_attempts=2 probe_ok=1 ...`
- `[test100] PASS`

## 结论
- V2 自动解冻能力在真实环境下可复现。
- 故障窗口内触发冻结，故障结束后恢复下发，满足“失败关闭 + 条件恢复”的工程语义。
