# 100 UAV 时延/速率退化根因定位与修复报告（纯 DPDK）

日期：2026-03-05 12:25:57

## 目标
在 100 UAV / 100 region 场景下，同时关注：
- 时延（latency）
- 速率（throughput）
并定位长跑退化根因。

## 根因定位过程
### 1) 增加可诊断输出
在 `cloud_vmmu_batch_api.c` 的 `bench-cmd-rw` 中新增：
- 每轮输出：`BENCH_ITER idx=...`
- 错误分解：`err_set_session/err_write/err_read/err_mismatch`
- 写错误分解：`err_write_enotfound/err_write_ereplay/err_write_elate/err_write_other`

### 2) 实测发现
`BENCH_ITER=12`（修复前）出现规律性退化：
- `idx=0..7`: 全部成功，但时延逐轮上升（约 21ms -> 174ms）
- `idx=8`: 开始出现失败（`err_write_enotfound=11`）
- `idx=9..11`: 全部失败（`err_write_enotfound=100`）

结论：失败类型几乎全部是 `write -> ENOTFOUND`，属于写确认路径超时/未收敛。

### 3) 关键代码根因
`fc_runtime_client_set_session()` 每次切 session 时把 `req_seq` 重置为 `1`：
- 多 UAV / 多 session 切换下，会持续触发重放路径与确认异常
- 导致时延堆积，最终演化为 `ENOTFOUND` 大量失败

## 修复
1. `runtime_client.c`
- 修改 `fc_runtime_client_set_session()`：不再重置 `req_seq`

2. `cloud_edge_region_bootstrap.c`
- 100 UAV 从“共享 session”改为“每 UAV 独立 session”（`base + uav_id`）

3. `cloud_vmmu_batch_api.c`
- 保留每轮曲线与错误分解，作为后续回归基线

## 修复后实测（真实环境）
命令：
```bash
BENCH_ITER=30 bash /home/zyren/VMMU/scripts/test_100_region_correctness.sh
```

结果：
- 功能：`PASS`
- `pair_ok=3000, pair_err=0`
- `latency_us_p50=18000`
- `latency_us_p95=18003`
- `latency_us_p99=19000`
- `op_per_sec=112.015`

## 对比（修复前 -> 修复后）
- 30轮错误率：`2111/3000` -> `0/3000`
- P99：`108000 us` -> `19000 us`
- 速率：`6.59 ops/s` -> `112.015 ops/s`

## 结论
当前在 100 UAV / 100 region 场景下，时延与速率都显著改善，且长跑不再退化。
后续可在此基线上继续压低时延（例如目标 <10ms）。
