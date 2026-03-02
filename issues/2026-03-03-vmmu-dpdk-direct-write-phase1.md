# Issue: VMMU 纯 DPDK 内存直写改造（Phase-1）

## 背景
- 目标架构是 `DPDK` 数据面下的内存到内存安全直写，不以内核 `socket` 路径作为主实现。
- 当前仓库中存在 `runtime_udp_bench/runtime_udp_server` 这类 socket 基线路径，适合调试，不应作为最终论文主结果路径。
- 协议线长 ABI 固定为 `1088B`：
  - `reg0`：64B（VMMU 语义控制区）
  - `reg1..reg16`：1024B（payload 区）

## 本 Issue 目标（Phase-1）
1. 冻结并显式化 `1088B` ABI（代码硬约束，防止误改）。
2. 在客户端传输层抽象中为 DPDK 后端预留接口，避免继续耦合 socket 语义。
3. 形成中文开发留痕（issue/pr/commit 对应关系）。

## 非目标（Phase-1 不做）
- 不做完整 DPDK 后端收发闭环替换。
- 不做性能冲刺优化与论文最终数据采样。
- 不做安全加固扩展（按当前研究优先级后置）。

## 验收标准
- 编译期静态断言保证：
  - `reg0 == 64B`
  - `reg1..reg16 == 1024B`
  - `wire payload == 1088B`
- 文档明确：
  - `reg0` 在“线长上固定 64B”，但“业务语义上允许部分字段在某些 opcode 不使用”。
- 有后续 PR 拆分计划并可按 Git Flow 执行。

## Git Flow 执行计划
1. `feature/vmmu-dpdk-wire-abi-freeze`
   - 固化 1088B ABI 常量与静态断言。
2. `feature/vmmu-dpdk-transport-abstraction`
   - `runtime_client` 增加 DPDK 传输后端抽象入口（先不替换全部调用方）。
3. `feature/vmmu-dpdk-end2end-minimal`
   - 最小可运行 DPDK 直写链路（write + basic ack/commit）。

## PR 草案（中文）
- PR-1：冻结 1088B 寄存器 ABI，防止协议长度漂移。
- PR-2：runtime_client 传输层去 socket 绑定，接入 DPDK 后端接口。
- PR-3：最小 DPDK 直写闭环与验证脚本。

## 风险与回滚
- 风险：改造过程中 socket 基线脚本与 DPDK 主路径数据被混淆。
- 对策：报告中必须显式列出 transport 路径标签（`legacy-socket` / `dpdk-mainline`）。
- 回滚：每个 PR 独立可回滚，不跨 PR 混入协议字段改动。
