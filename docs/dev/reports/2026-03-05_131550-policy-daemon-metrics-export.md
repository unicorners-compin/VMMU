# Policy Daemon 指标导出（CSV）与可追踪验证

日期：2026-03-05 13:15:50

## 目标
在 policy daemon fail-close E2E 基础上，补齐“工业可追踪”能力：
- 将运行指标结构化落盘（CSV）；
- 测试脚本自动校验指标文件存在且包含 summary。

## 代码变更
1. `flowcore_l2fwd_optimize_v3/cloud_vmmu_policy_daemon.c`
- 新增环境变量：
  - `POLICY_METRICS_PATH`
- 新增 CSV 导出：
  - 头：`phase,round,ok_writes,read_err,write_err,frozen_uav,frozen_skip,freeze_events,unfreeze_events,probe_attempts,probe_ok`
  - 周期行：`progress,...`
  - 结束行：`summary,...`

2. `scripts/test_policy_daemon_failclose.sh`
- 运行 daemon 时注入：`POLICY_METRICS_PATH=/tmp/policy_failclose_metrics.csv`
- 结束后拉取容器内 CSV 到宿主机 `/tmp/policy_failclose_metrics.csv`
- 自动校验：
  - CSV 头存在
  - `summary` 行存在

## 实测命令
```bash
bash /home/zyren/VMMU/scripts/test_policy_daemon_failclose.sh
```

## 结果
- fail-close 演练通过（freeze + unfreeze）
- policy daemon 输出 `RESULT: OK`
- CSV 指标文件校验通过（header + summary）
- 脚本整体输出：`[policy-failclose] PASS`

## 结论
当前 policy daemon 已具备“状态机可观测 + 结构化落盘 + 自动验收”能力，可作为后续长期压测与运维基线输入。
