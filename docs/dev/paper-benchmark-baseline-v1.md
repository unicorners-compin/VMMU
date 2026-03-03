# 论文口径基线（paper_v1）

本基线用于统一 VMMU 语义实验口径，默认由 `scripts/run_vmmu_realnet_simulation.sh` 自动应用。

## 参数固定值
- `BASELINE_PROFILE=paper_v1`
- `PROFILES=baseline,metro,wan,harsh`
- `PAYLOAD=262144`
- `DURATION=2`
- `ACK_WINDOW=16`
- `REPAIR_MAX_ROUNDS=3`
- `COMMIT_INTERVAL=8`
- `QUERY_INTERVAL=32`
- `EPOCH_BYTES=1048576`
- `BASELINE_BYTES=67108864`
- `BASELINE_CHUNK=1024`
- `RUNS_PER_CASE=3`
- `CASE_TIMEOUT_SEC=45`
- `ENABLE_FASTPROTO=0`
- `ENABLE_QUIC=0`

## 报告健康门禁
`overall_health` 规则：
- `PASS`: `rc=0` 且 `ok_runs` 满额 且 `fail_rounds=0` 且 `replay_late_total=0`
- `WARN`: 未失败但存在风险信号（如 `fail_rounds>0` 或 `replay_late_total>0`）
- `FAIL`: `rc!=0` 或 `ok_runs` 不满

## 使用方式
- 默认直接运行：
  - `bash scripts/run_vmmu_realnet_simulation.sh`
- 自定义口径：
  - `BASELINE_PROFILE=custom ... bash scripts/run_vmmu_realnet_simulation.sh`
