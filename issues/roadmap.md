# 开发任务路线图（Issue Roadmap）

## 当前激活 Issue
- 2026-03-03：`VMMU 纯 DPDK 内存直写改造（Phase-1）`
  - 见：`issues/2026-03-03-vmmu-dpdk-direct-write-phase1.md`
- 2026-03-03：`VMMU DPDK 传输后端接入（Phase-2）`
  - 见：`issues/2026-03-03-vmmu-dpdk-transport-phase2.md`
- 2026-03-03：`VMMU DPDK 端到端入口打通（Phase-3）`
  - 见：`issues/2026-03-03-vmmu-dpdk-e2e-phase3.md`

## Epic A：协议与运行时基础
- A1：冻结 v1 控制头（64B）字段与兼容策略。
- A2：定义会话模型（session_id、req_id、有序性、重放窗口）。
- A3：完成 remote_malloc/free 生命周期与 generation 防护。
- A4：完成 `IPv6:vaddr` 语义下的 write/read 访问规则。

## Epic B：滑动窗口与可靠传输
- B1：发送端窗口管理与 inflight 状态机。
- B2：接收端 ACK 策略（窗口 ACK + 完成 ACK）。
- B3：重传机制（超时、退避、重试上限）。
- B4：乱序重组与重复包抑制（bitmap）。

## Epic C：性能优化
- C1：AVX512 1024B 写入路径正确性与性能验证。
- C2：批量收发与队列参数优化。
- C3：内存池/NUMA 布局优化。
- C4：性能测试体系（吞吐、P95/P99 延迟）。

## Epic D：安全加固
- D1：peer 白名单与接口范围约束。
- D2：控制包 HMAC 认证。
- D3：重放防护实现与验证。
- D4：协议解析与内存访问 fuzz/边界测试。

## Epic E：Doorbell 与宿主机联动
- E1：doorbell 消息协议定义与版本控制。
- E2：宿主机 agent 参考实现。
- E3：doorbell 幂等与去重机制。

## Epic F：可靠性与运维
- F1：故障注入（丢包/乱序/重复/抖动）测试套件。
- F2：指标与结构化日志标准化。
- F3：SLO 仪表盘与告警阈值。
- F4：24 小时稳定性与泄漏检查。
