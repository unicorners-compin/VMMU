# PR 草稿：VMMU DPDK 传输后端接入（Phase-2）

## 关联 Issue
- [issues/2026-03-03-vmmu-dpdk-transport-phase2.md](/home/zyren/VMMU/issues/2026-03-03-vmmu-dpdk-transport-phase2.md)

## 变更摘要
1. 新增 DPDK 传输模块（`runtime_dpdk_transport.*`）：
   - 基于 `rte_eth_tx_burst/rte_eth_rx_burst`。
   - 固定承载 `1088B` runtime payload。
2. 新增客户端初始化接口：
   - `fc_runtime_client_init_dpdk(...)`
3. 新增 VMMU 语义层直连入口：
   - `vmmu_open_dpdk(...)`
4. Makefile 纳入新对象文件，保证 demo 链接可用。
5. 采纳顾问建议，在 DPDK 接收侧增加 `req_id/opcode/session` 匹配过滤，降低误收包风险。

## 验证
- `runtime_dpdk_transport.c` 语法检查通过。
- `runtime_client_dpdk.c` 语法检查通过。
- `make vmmu-api-demo` 通过。

## 风险提醒
- 当前未做 req_id 级别并发匹配，先用于最小闭环。
- 当前未引入 burst 批处理优化，性能结论需在 Phase-3 后采样。
