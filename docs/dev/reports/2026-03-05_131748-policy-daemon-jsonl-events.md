# Policy Daemon JSONL 事件导出验证报告

日期：2026-03-05 13:17:48

## 目标
在 CSV 指标导出的基础上，增加 JSONL 事件流导出，便于前端可视化和在线事件分析。

## 改动
1. `flowcore_l2fwd_optimize_v3/cloud_vmmu_policy_daemon.c`
- 新增 `POLICY_EVENTS_PATH`：导出 JSONL 事件
- 事件类型：
  - `failclose_freeze`
  - `failclose_unfreeze`
  - `progress`
  - `summary`

2. `scripts/test_policy_daemon_failclose.sh`
- 运行时注入：`POLICY_EVENTS_PATH=/tmp/policy_failclose_events.jsonl`
- 自动拉取并校验：
  - 必须包含 `failclose_freeze`
  - 必须包含 `failclose_unfreeze`
  - 必须包含 `summary`

## 实测命令
```bash
bash /home/zyren/VMMU/scripts/test_policy_daemon_failclose.sh
```

## 结果
- `freeze/unfreeze` 事件触发成功
- daemon `RESULT: OK`
- CSV 与 JSONL 校验全部通过
- 输出：`[policy-failclose] PASS`

## 结论
当前 policy daemon 已形成“双轨可观测”：
- CSV：聚合指标
- JSONL：事件流
满足后续接前端与自动化分析的基础要求。
