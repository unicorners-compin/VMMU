# PR: Cloud-Edge Runtime Phase 2（Bridge 模块化）

日期：2026-03-04  
分支：`feature/32-cloud-edge-runtime-phase2`  
状态：Done

## 1. 本轮目标

在现有 `cloud_edge_mavsim_demo` 基础上，把 edge 侧“内存命令 -> MAVLink-sim -> 状态回写”逻辑从主流程中拆出，形成可复用的 runtime bridge 模块。

## 2. 顾问争执结论（两轮）

1. 必须把 edge 逻辑抽成独立模块，避免继续把协议转换硬编码在单文件内。  
2. 保持仓库可运行优先，不引入新外部依赖。  
3. 用真实门禁指标验证模块化后没有功能退化。

## 3. 代码变更

1. 新增 `flowcore_l2fwd_optimize_v3/edge_runtime_bridge.h`
   - 定义 `uav_state/cloud_cmd/mavsim_frame/edge_bridge` 结构
   - 定义 `edge_bridge_init/edge_bridge_apply` 接口

2. 新增 `flowcore_l2fwd_optimize_v3/edge_runtime_bridge.c`
   - 实现帧封包校验（magic + crc）
   - 实现 bridge tick 频率控制（`edge_hz`）
   - 实现状态回写更新（位置/电量/时间戳）

3. 修改 `flowcore_l2fwd_optimize_v3/cloud_edge_mavsim_demo.c`
   - 接入 bridge 模块
   - 支持第三参数 `edge_hz`
   - 指标输出增加 `edge_hz`
   - 移除主文件内硬编码 frame 处理逻辑

4. 修改 `flowcore_l2fwd_optimize_v3/Makefile`
   - `cloud-edge-mavsim-demo` 增加 `build/edge_runtime_bridge.o` 链接

5. 修改 `scripts/run_cloud_edge_mavsim_demo.sh`
   - 增加 `EDGE_HZ` 参数（默认 `100000`）
   - 运行命令透传第三参数

6. 修复 `flowcore_l2fwd_optimize_v3/runtime.h`
   - 补齐 `FC_RUNTIME_ELATE_REPLAY = 8` 常量定义，修复当前分支编译断点

## 4. 验收命令与结果

1. `make cloud-edge-mavsim-demo`
   - `cmd_success_rate=100.0000`
   - `mavsim_frame_ok_rate=100.0000`
   - `e2e_latency_p99_us=82`

2. `UAVS=16 ROUNDS=300 make cloud-edge-mavsim-demo`
   - `cmd_success_rate=100.0000`
   - `mavsim_frame_ok_rate=100.0000`
   - `e2e_latency_p99_us=162`

## 5. 结论

- phase2 达成：edge 侧协议转换逻辑已模块化，可作为后续“单独 edge runtime 进程化”的直接基座。  
- 在默认门禁阈值下，功能与指标均通过。
