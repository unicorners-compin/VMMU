# PR: 云端直控 + Edge MAVLink 模拟闭环（Phase 1）

日期：2026-03-03  
作者：Codex  
状态：Done

## 1. 目标

在不接外部 ROS2/PX4 的前提下，先跑通“云端 VMMU 控制 -> edge 转协议 -> UAV 状态回写”的闭环。

本阶段使用 `MAVLink-sim`（轻量帧）替代真实 MAVLink。

## 2. 变更

1. `flowcore_l2fwd_optimize_v3/cloud_edge_mavsim_demo.c`
2. `flowcore_l2fwd_optimize_v3/Makefile`
3. `scripts/run_cloud_edge_mavsim_demo.sh`
4. `Makefile`

## 3. 闭环语义

每轮执行：

1. 云端读 `state_region[i]`，计算 `cloud_cmd`
2. 云端写 `cmd_region[i]`（`store+commit+wait`）
3. edge 读命令，编码 `MAVLink-sim frame`
4. edge 解码 frame，驱动 UAV 运动学模拟更新状态
5. edge 写回 `state_region[i]`
6. 云端回读状态并统计端到端时延

## 4. 输出指标

- `cmd_success_rate`
- `mavsim_frame_ok_rate`
- `e2e_latency_avg_us`
- `e2e_latency_p99_us`

脚本默认 gate：

- `cmd_success_rate >= 99.90%`
- `mavsim_frame_ok_rate >= 99.90%`
- `e2e_latency_p99_us <= 5000`

## 5. 运行命令

```bash
make -C /home/zyren/VMMU cloud-edge-mavsim-demo
```

放大规模：

```bash
UAVS=16 ROUNDS=300 make -C /home/zyren/VMMU cloud-edge-mavsim-demo
```

## 6. 实测结果（本次）

1. `UAVS=8 ROUNDS=200`
- `cmd_success_rate=100.0000`
- `mavsim_frame_ok_rate=100.0000`
- `e2e_latency_p99_us=71`

2. `UAVS=16 ROUNDS=300`
- `cmd_success_rate=100.0000`
- `mavsim_frame_ok_rate=100.0000`
- `e2e_latency_p99_us=139`

## 7. 边界

- 当前在单进程 mock runtime 下验证语义和指标，不代表真实网络栈性能。
- 下一阶段可把 `MAVLink-sim` 编解码层替换为真实 MAVLink UDP 适配。
