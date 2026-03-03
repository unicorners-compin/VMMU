# PR: 云端直控多 UAV（仅 VMMU 函数）Phase 1

日期：2026-03-03  
作者：Codex  
状态：Done

## 1. 目标

实现“云端代码只通过 `vmmu_*` 系列函数直接操作多 UAV”的可运行模板，不引入额外控制框架。

## 2. 关键实现

文件：

1. `flowcore_l2fwd_optimize_v3/cloud_direct_vmmu_control_demo.c`
2. `flowcore_l2fwd_optimize_v3/Makefile`
3. `scripts/run_cloud_direct_vmmu_demo.sh`
4. `Makefile`

云端控制循环（每 UAV 每轮）：

1. `vmmu_store(state_region_i)` + `vmmu_commit/wait`（状态发布）
2. `vmmu_load(state_region_i)`（云端读取状态）
3. 云端算法计算控制命令
4. `vmmu_store(cmd_region_i)` + `vmmu_commit/wait`（下发控制）

多 UAV 绑定与映射：

- `vmmu_bind_peer(token_i, ip_i)`
- `vmmu_malloc_on(token_i, sizeof(state/cmd))`

## 3. 指标与门禁

脚本 `run_cloud_direct_vmmu_demo.sh` 解析并 gate：

- `control_latency_avg_us`（默认 `<=3000`）
- `control_latency_max_us`（默认 `<=10000`）
- `commit_success_rate`（默认 `>=99.90%`）

## 4. 执行命令

```bash
make -C /home/zyren/VMMU cloud-direct-vmmu-demo
```

可调参数：

```bash
UAVS=16 ROUNDS=300 make -C /home/zyren/VMMU cloud-direct-vmmu-demo
```

## 5. 备注

- 当前为 mock exchange 场景，重点验证“云端直控 API 编程模型”。
- 下一阶段可接 Docker/OVS 网络扰动，观察时延/成功率退化曲线。
