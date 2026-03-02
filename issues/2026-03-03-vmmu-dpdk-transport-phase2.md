# Issue: VMMU DPDK 传输后端接入（Phase-2）

## 目标
- 在不破坏现有调用路径的前提下，为 `runtime_client` 提供可用的 DPDK 传输后端。
- 保持 `1088B` 固定线长 ABI，不引入协议尺寸漂移。

## 本次完成
1. 新增 DPDK 传输模块：
   - `runtime_dpdk_transport.h`
   - `runtime_dpdk_transport.c`
2. 新增客户端 DPDK 初始化入口：
   - `fc_runtime_client_init_dpdk(...)`
   - 文件：`runtime_client_dpdk.c`
3. 新增 VMMU API 入口：
   - `vmmu_open_dpdk(...)`
   - 文件：`vmmu_api.c/.h`
4. Makefile 接入：
   - `runtime_client_dpdk.o`
   - `runtime_dpdk_transport.o`
5. `vmmu-api-demo` 编译通过，证明链接链路可用。

## 设计说明
- DPDK 后端采用 `rte_eth_tx_burst/rte_eth_rx_burst` 收发。
- 报文格式为：
  - `Ethernet Header` + `1088B runtime payload`
- 默认 `ether_type=0x88B5`，可配置覆盖。
- `timeout_ms` 通过 `rte_get_timer_cycles()` 轮询控制。

## 顾问意见采纳记录（Gemini）
- 顾问高风险点：
  1. 缺少请求-响应关联，可能误收包。
  2. 并发访问同一 transport 实例会竞争。
  3. 仅靠 ether_type 过滤过宽。
- 已采纳：
  - 在接收侧新增 `magic/version/req_id/opcode/session_id` 过滤匹配。
  - 文档中明确当前后端为“单实例串行访问”假设。
- 待 Phase-3：
  - 并发请求队列与 req_id 分发表。
  - 报文头更强校验（可选 checksum/扩展校验）。

## 当前边界
- 当前为最小可用后端，尚未完成：
  - 多请求并发匹配（req_id 维度过滤）
  - 批量发送/接收优化
  - 与现有仿真脚本完全切换到 DPDK 主路径

## 下一步（Phase-3）
1. 在真实 DPDK 链路上跑 `remote_write + ack/commit/query` 闭环。
2. 在 `payload=1024B` 固定口径下输出 `Gbps + pps`。
3. socket 路径降级为 `legacy-debug`，报告主结果仅保留 DPDK。
