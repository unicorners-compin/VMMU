# PR: 云端直控远端 UAV（通过 Edge Memory）Phase 1

日期：2026-03-04  
分支：`develop`  
状态：Done

## 1. 目标

新增一个“云端纯控制器”程序，使云端代码仅通过 `vmmu_*` 系列函数操作 edge memory：

- `vmmu_load(state)` 读取 UAV 状态
- `vmmu_store(cmd) + vmmu_commit + vmmu_wait` 写入控制命令

本阶段不把 edge/UAV 执行逻辑混在控制器进程里。

## 2. 变更文件

1. `flowcore_l2fwd_optimize_v3/cloud_edge_memory_controller.c`
2. `flowcore_l2fwd_optimize_v3/Makefile`
3. `scripts/run_cloud_edge_memory_controller_demo.sh`
4. `Makefile`

## 3. 程序能力

支持两种模式：

- `mock`：本机闭环验证（默认）
- `udp`：通过 UDP exchange 对接远端 edge runtime（预留联调）

命令格式：

```bash
./cloud-edge-memory-controller-demo [uav_count] [rounds] [mock|udp] [peer_ip4] [udp_port] [sleep_us]
```

## 4. 指标输出

- `read_ok`
- `write_ok`
- `loop_avg_us`
- `loop_max_us`

脚本 gate：

- `write_ok >= 1`
- `loop_max_us <= 5000`

## 5. 实测结果

1. `make cloud-edge-controller-demo`
- `uav_count=8 rounds=200`
- `read_ok=1600`
- `write_ok=1600`
- `loop_avg_us=6.96`
- `loop_max_us=22`

2. `UAVS=16 ROUNDS=300 make cloud-edge-controller-demo`
- `read_ok=4800`
- `write_ok=4800`
- `loop_avg_us=4.88`
- `loop_max_us=22`

## 6. 结论

云端“只写算法、只调 vmmu 函数”这条主线已可运行。  
下一步可直接把 `udp` 模式接到独立 edge runtime 进程，做跨机联调。
