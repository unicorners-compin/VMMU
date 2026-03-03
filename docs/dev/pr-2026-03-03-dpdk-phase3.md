# PR 草稿：VMMU API Demo 打通 DPDK 端到端入口（Phase-3）

## 关联 Issue
- [issues/2026-03-03-vmmu-dpdk-e2e-phase3.md](/home/zyren/VMMU/issues/2026-03-03-vmmu-dpdk-e2e-phase3.md)

## 变更摘要
1. `vmmu_api_demo` 增加 transport 参数：`mock|dpdk`。
2. `dpdk` 模式下新增环境变量配置读取（port/queue/mac/ether_type）。
   - 支持 `VMMU_DPDK_EAL_ARGS` 注入额外 EAL 参数（用于 vdev 等场景）。
3. demo 内接入 `fc_runtime_dpdk_transport_init(...) + vmmu_open_dpdk(...)`。
4. `mock` 模式行为保持原样，兼容已有回归流程。
5. 新增 `runtime-dpdk-server` 作为对端 runtime（纯 DPDK path）。
6. 新增 DPDK E2E 运行手册。

## 运行方式
- mock:
  - `./vmmu-api-demo 4096 mock`
- dpdk:
  - `VMMU_DPDK_DST_MAC=aa:bb:cc:dd:ee:ff ./vmmu-api-demo 4096 dpdk`
  - 可选：`VMMU_DPDK_PORT/VMMU_DPDK_RXQ/VMMU_DPDK_TXQ/VMMU_DPDK_ETHER_TYPE`

## 风险与说明
- dpdk 模式依赖真实对端 runtime，否则 `wait/load` 可能超时。
- 当前仍为单实例串行模型，并发优化在后续提交处理。
- 当前执行环境无可用 DPDK ethdev 端口（`setup_port err=-1`），需在真实 DPDK 环境执行闭环。
- 已验证容器内 `net_af_packet` vdev 方案可跑通 `transport=dpdk` 闭环。
