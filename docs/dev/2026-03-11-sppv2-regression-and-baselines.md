# 2026-03-11 SPPv2 回归与对比实验记录

## 今日目标
- 完成 node2 AF_XDP/SPPv2 路径增强与回归。
- 增加应用层抗乱序/重放对比基线。
- 增加 cloud-only vs in-network SPP 任务级仿真。

## 代码变更
- `scripts/ebpf/vmmu_node2_afxdp_user.c`
  - 新增可配置 SPPv2 模式：`1x1/2x2/3x3`。
  - 新增可选转发能力：将识别的 VMMU payload 转发到指定收端。
  - 日志增强：输出模式与计数统计。
- `scripts/enable_node2_vmmu_afxdp.sh`
  - 增加 `SPPV2_ENABLE/SPPV2_MODE/SPPV2_WIDTH_CHUNKS/FORWARD_*` 参数传递。
- 新增脚本：
  - `scripts/test_node2_sppv2_image_e2e.sh`
  - `scripts/bench_node2_sppv2_modes.sh`
  - `scripts/bench_app_anti_reorder_replay.sh`
  - `scripts/bench_spp_vs_baselines_minimal.sh`
  - `scripts/compare_cloud_vs_spp_image_task.sh`
- `Makefile`
  - 新增目标：
    - `node2-sppv2-image-e2e-test`
    - `node2-sppv2-mode-bench`
    - `app-anti-reorder-replay-bench`
    - `spp-vs-baselines-min-bench`
    - `cloud-vs-spp-image-task`

## 关键实验结论

### 1) 图片 E2E（node2 AF_XDP + SPPv2 路径）
- 结果：通过。
- 指标：`received_chunks=16/16`, `mse=0`, `max_diff=0`。

### 2) SPP 模式基准（no_sppv2 / 1x1 / 2x2 / 3x3）
- 已支持 bps/Mbps 输出。
- 结论：在当前链路与负载下，模式间吞吐同量级，3x3 开销相对更高。

### 3) 应用层算法对比（none/seq/bitmap/lru/arq/arq_strict/fecxor）
- 已实现并统一口径输出：`success_rate`、`replay_intercept_rate`、`recv_mbps`。
- 结论：
  - `bitmap/lru` 在乱序+重放下表现稳定（高成功率+高重放拦截）。
  - `seq-only` 在乱序场景明显退化。
  - `arq` 成功率高但吞吐下降明显（重传成本）。

### 4) 最小矩阵（SPP vs 强基线）
- 脚本：`make spp-vs-baselines-min-bench`。
- 场景：`none/reorder15/replay5/reorder15+replay5`。
- 算法：`bitmap/lru/arq/fecxor/sppv2_1x1/sppv2_2x2/sppv2_3x3`。
- 输出：
  - 原始数据：`/tmp/spp_vs_baselines_min/raw.csv`
  - 均值数据：`/tmp/spp_vs_baselines_min/avg.csv`

### 5) cloud-only vs in-network SPP 任务仿真
- 脚本：`make cloud-vs-spp-image-task`。
- 最近一次结果：
  - cloud: `ok=1`, `ttfr_ms=1121.703`, `ttc_ms=1191.829`
  - spp: `ok=1`, `ttfr_ms=1119.569`, `ttc_ms=1191.460`
  - `ttc_improvement_pct=0.03`
- 结论：当前算子强度下时效差异较小，后续应提高算子/并发负载。

## 当前状态与后续建议
- 当前分支可继续用于“鲁棒性收益 + 相对开销”论文矩阵补齐。
- 下一步优先：
  1. 增加多次重复统计（均值/方差/CI）自动导出。
  2. 提高任务负载（更重算子/多流）验证任务时效增益。
  3. 将 SPP 的重放拦截口径与强基线完全对齐。
