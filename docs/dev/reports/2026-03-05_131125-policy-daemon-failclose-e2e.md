# Policy Daemon Fail-Close E2E 验证报告（纯 DPDK）

日期：2026-03-05 13:11:25

## 本次目标
将 fail-close 能力从基准工具扩展到云端策略进程 `cloud_vmmu_policy_daemon`，并做真实端到端验证。

## 代码变更
1. `flowcore_l2fwd_optimize_v3/cloud_vmmu_policy_daemon.c`
- 增加 fail-close 状态机：
  - 连续失败阈值冻结（`POLICY_FAILCLOSE_THRESHOLD`）
  - 周期探测解冻（`POLICY_FAILCLOSE_PROBE_INTERVAL` + `POLICY_FAILCLOSE_UNFREEZE_SUCCESSES`）
- 增加按 UAV session 切换：每次 read/write 前调用 `fc_runtime_client_set_session`
- 增加可观测指标：
  - `read_err/write_err/frozen_uav/frozen_skip/freeze_events/unfreeze_events/probe_attempts/probe_ok`
- 增加故障注入参数（用于演练）：
  - `POLICY_FAILCLOSE_INJECT_UAV_ID`
  - `POLICY_FAILCLOSE_INJECT_FROM_ROUND`
  - `POLICY_FAILCLOSE_INJECT_UNTIL_ROUND`

2. `scripts/test_policy_daemon_failclose.sh`
- 新增 E2E 脚本：
  - 起云边 DPDK 环境
  - 启 runtime + bootstrap map
  - 运行 policy daemon fail-close 演练
  - 自动校验 `freeze/unfreeze/RESULT: OK`

## 实测命令
```bash
bash /home/zyren/VMMU/scripts/test_policy_daemon_failclose.sh
```

## 关键输出
- `FAILCLOSE_EVENT freeze uav=7 round=2 consec_fail=2`
- `FAILCLOSE_EVENT unfreeze uav=7 round=4`
- `METRIC freeze_events=1`
- `METRIC unfreeze_events=1`
- `[policy-failclose] PASS`

## 结论
- fail-close 能力已从 bench 工具扩展到真实策略进程主循环。
- 在纯 DPDK 云边链路中，冻结与自动解冻均可复现，且具备指标可观测。
