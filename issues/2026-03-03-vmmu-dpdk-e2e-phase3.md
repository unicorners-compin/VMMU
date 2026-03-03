# Issue: VMMU DPDK 端到端入口打通（Phase-3）

## 目标
- 在 `vmmu_api_demo` 层打通 DPDK 入口，让正式语义 API（`vmmu_open/vmmu_commit/vmmu_wait`）可直接切到 DPDK backend。
- 保持 `1088B` 固定线长 ABI，不引入 socket-only 依赖。

## 本次完成
1. `vmmu_api_demo` 支持双模式：
   - `mock`（默认，本地回环）
   - `dpdk`（真实网卡收发）
2. `dpdk` 模式新增运行参数读取：
   - `VMMU_DPDK_PORT`（默认0）
   - `VMMU_DPDK_RXQ`（默认0）
   - `VMMU_DPDK_TXQ`（默认0）
   - `VMMU_DPDK_ETHER_TYPE`（默认`0x88B5`）
   - `VMMU_DPDK_DST_MAC`（必填）
   - `VMMU_DPDK_EAL_ARGS`（可选，追加 EAL 参数，如 vdev）
3. demo 内部接入：
   - DPDK 端口初始化（queue setup / dev start）
   - `fc_runtime_dpdk_transport_init(...)`
   - `vmmu_open_dpdk(...)`
4. 新增对端程序：
   - `runtime-dpdk-server`（纯 DPDK `rx/tx burst + fc_runtime_handle`）
5. 新增运行手册：
   - `docs/dev/vmmu-dpdk-e2e-runbook.md`

## 验证
- `make vmmu-api-demo` 编译通过。
- `make runtime-dpdk-server` 编译通过。
- `./vmmu-api-demo 4096 mock` 通过。
- 容器内 `vdev(net_af_packet)` 方案已跑通：
  - 服务端：`runtime-dpdk-server`（vmmu-rx, `--vdev=net_af_packet0,iface=eth1 --no-pci`）
  - 客户端：`vmmu-api-demo 4096 dpdk`（vmmu-tx，同样 vdev 参数）
  - 结果：`PASS: bytes=4096 epoch=1 transport=dpdk`

## 当前边界
- `dpdk` 模式需有对端 runtime 处理端，否则会超时。
- 当前是单实例串行访问假设，尚未做多请求并发分流。
- 当前 runtime 堆内存在部分 no-huge 容器环境下 `rte_zmalloc` 可能失败，已增加 `calloc` 兜底，保证功能链路可用。

## 下一步
1. 增加 DPDK 对端最小 runtime server 运行说明/脚本。
2. 跑第一版 DPDK e2e（`store->commit->wait->load`）闭环结果。
3. 统一输出 `Gbps + pps(1024B payload口径)`。
