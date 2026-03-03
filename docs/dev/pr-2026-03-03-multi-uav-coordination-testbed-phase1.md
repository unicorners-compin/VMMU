# PR: 多 UAV 协同能力测试床（Phase 1）

日期：2026-03-03  
作者：Codex  
状态：Done

## 1. 目标

围绕“多 UAV 通过 edge 内存进行协同编程”主线，先落地最小可运行测试床：

- 每个 UAV 使用独立 region 写入状态（符合现有模型）
- 调度器读取所有 UAV 状态并写回决策
- UAV 回读决策并统计协同结果

本阶段不引入分布式一致性协议，不引入额外大型依赖。

## 2. 变更文件

1. `flowcore_l2fwd_optimize_v3/msmp_multi_uav_demo.c`
2. `flowcore_l2fwd_optimize_v3/Makefile`
3. `scripts/run_multi_uav_coord_demo.sh`
4. `Makefile`

## 3. 核心流程

每一轮（round）执行：

1. UAV_i 计算 `proposed_cell`，写入自己的 `state_region_i`（store+commit+wait）
2. 调度器读取全部 state，执行唯一化分配策略（冲突时顺延分配）
3. 调度器写回每个 `decision_region_i`（store+commit+wait）
4. UAV_i 回读决策并校验 `(uav_id, round_id, valid)`

## 4. 量化指标

程序输出 `METRIC` 行，脚本解析并做阈值 gate：

- `decision_success_rate`：决策回读成功率（默认阈值 `>=99.90%`）
- `p99_loop_us`：每次协同环路时延 P99（默认阈值 `<=5000us`）
- `final_conflict_rate`：调度后冲突率（默认阈值 `<=1e-6`）

附加观测：

- `raw_conflict_rate`：调度前提案冲突率
- `avg_loop_us`
- `throughput_ops_per_sec`

## 5. 执行方式

一键命令：

```bash
make -C /home/zyren/VMMU multi-uav-demo
```

可调参数（示例）：

```bash
UAVS=16 ROUNDS=300 CELLS=64 make -C /home/zyren/VMMU multi-uav-demo
```

## 6. 工程边界

- 当前为 mock exchange（单进程 runtime）验证协同语义闭环与算法行为。
- 下一阶段可把同一套指标接到 Docker/OVS 网络环境，评估网络扰动下的协同退化曲线。
