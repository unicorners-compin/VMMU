# 云-边多UAV纯DPDK闭环复现实验手册（v1）

## 1. 目标与约束

- 目标：复现“云端算法通过 VMMU read/write 驱动 edge runtime，再由 edge bridge 发布 `/swarm/mission_targets_vmmu`”的闭环。
- 约束：主链路仅允许 DPDK；禁止 UDP 回退。

## 2. 拓扑与角色

- `vmmu-tx`：云端容器（bootstrap + policy）。
- `vmmu-rx`：edge runtime 容器（`runtime-dpdk-server`）。
- `vmmu-edge-bridge`：edge bridge 容器（`swarm_uav_manager_node + vmmu_runtime_bridge.py`）。
- OVS：`vmmu-br0`，三容器均接入，bridge 与 runtime 为独立 MAC。

## 3. 一键闭环（快速验证）

在 `VMMU` 仓库根目录执行：

```bash
bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh
```

期望输出：
- `RESULT: OK`（bootstrap）
- `/swarm/mission_targets_vmmu` 出现 `uav_0..uav_n` 目标
- 最终 `[closed-loop] PASS`

## 4. 30分钟稳定性测试

执行：

```bash
bash scripts/runtime_stability_30min_dpdk.sh
```

可调参数：

```bash
DURATION_SEC=1800 CHECK_INTERVAL_SEC=30 bash scripts/runtime_stability_30min_dpdk.sh
```

产物：
- 报告目录：`docs/dev/reports/`
- 报告文件：`YYYY-MM-DD_HHMMSS-dpdk-30min-stability.md`

判定标准：
- 脚本退出码为 `0`
- 报告结果为 `PASS`
- 期间无 `ETIMEOUT_TRANSPORT` 错误

## 5. 故障定位（最小集合）

1. 查看 runtime 进程
```bash
docker exec vmmu-rx pgrep -af runtime-dpdk-se
```

2. 查看 bridge 进程
```bash
docker exec vmmu-edge-bridge pgrep -af vmmu_runtime_bridge.py
```

3. 查看 cloud policy 进程
```bash
docker exec vmmu-tx pgrep -af cloud_vmmu_policy_daemon
```

4. 查看关键日志
```bash
docker exec vmmu-rx tail -n 120 /tmp/runtime_dpdk_server.log
docker exec vmmu-edge-bridge tail -n 120 /tmp/vmmu_runtime_bridge.log
docker exec vmmu-tx tail -n 120 /tmp/cloud_vmmu_policy_daemon.log
```

## 6. 本版本已移除内容（UDP相关）

- 已删除 UDP 专用源码：
  - `flowcore_l2fwd_optimize_v3/runtime_udp_server.c`
  - `flowcore_l2fwd_optimize_v3/runtime_udp_bench.c`
  - `flowcore_l2fwd_optimize_v3/udp_raw_rx.c`
  - `flowcore_l2fwd_optimize_v3/udp_raw_tx.c`
- 已删除 UDP 专用脚本：
  - `scripts/runtime_stability_10min.sh`
  - `scripts/compare_three_modes.sh`
  - `scripts/generate_repair_report.sh`
  - `scripts/run_cloud_edge_remote_runtime_e2e.sh`
  - `scripts/compare_fastproto_vs_tcp.sh`
  - `scripts/run_vmmu_realnet_simulation.sh`

## 7. 版本追踪建议

建议每次实验至少记录：
- Git commit id
- 执行命令与参数
- 报告文件路径
- 失败时三类日志（runtime / bridge / policy）

