# 2026-03-03 工作落盘（VMMU DPDK + OVS）

## 今日目标
- 固化 VMMU `1088B` 线长 ABI（`reg0=64B`, `reg1..reg16=1024B`）。
- 将 `runtime_client` 从 socket 绑定演进到可接 DPDK 后端。
- 在 `docker+ovs` 场景跑通 DPDK 语义闭环。

## 今日关键提交
1. `e139633` `feat(runtime): 冻结1088B寄存器ABI并补齐DPDK改造中文留痕`
2. `85ceec9` `feat(dpdk): 新增runtime_client的dpdk传输后端MVP`
3. `5200037` `feat(vmmu-api): 新增vmmu_open_dpdk入口并更新phase2文档`
4. `e866b95` `feat(demo): 打通vmmu_api_demo的dpdk运行入口`
5. `2ea3d8e` `feat(dpdk-e2e): 新增runtime-dpdk-server与端到端运行手册`
6. `a7625a3` `feat(dpdk-e2e): 支持VMMU_DPDK_EAL_ARGS并完善运行文档`
7. `79287ba` `fix(dpdk-runtime): 兼容无huge页场景并记录vdev闭环结果`

## 今日新增/更新文档
- `issues/2026-03-03-vmmu-dpdk-direct-write-phase1.md`
- `issues/2026-03-03-vmmu-dpdk-transport-phase2.md`
- `issues/2026-03-03-vmmu-dpdk-e2e-phase3.md`
- `docs/dev/pr-2026-03-03-dpdk-phase1.md`
- `docs/dev/pr-2026-03-03-dpdk-phase2.md`
- `docs/dev/pr-2026-03-03-dpdk-phase3.md`
- `docs/dev/vmmu-dpdk-e2e-runbook.md`

## 代码进展摘要
1. ABI 冻结
- `runtime.h` 中引入寄存器模型常量与静态断言，强制 `1088B` 不漂移。

2. DPDK 传输后端
- 新增：
  - `runtime_dpdk_transport.h/.c`
  - `runtime_client_dpdk.c`
- `runtime_client` 支持 `fc_runtime_client_init_dpdk(...)`。

3. VMMU 语义层
- 新增 `vmmu_open_dpdk(...)`，上层可直接走 DPDK backend。

4. E2E 程序
- `vmmu_api_demo` 支持 `mock|dpdk`。
- 新增 `runtime-dpdk-server`（DPDK 对端 runtime）。
- 支持 `VMMU_DPDK_EAL_ARGS` 注入 vdev 等 EAL 参数。

5. 兼容修复
- `runtime.c` 在 `rte_zmalloc` 失败时回退 `calloc`，保证 no-huge 容器场景可跑功能链路。

## 实测结论（今日）
1. DPDK 语义闭环（docker+ovs）
- 在容器内使用 `net_af_packet` vdev 方案成功跑通：
  - 服务端：`runtime-dpdk-server`
  - 客户端：`vmmu-api-demo ... dpdk`
  - 结果：`PASS: bytes=4096 epoch=1 transport=dpdk`

2. 同参对比（baseline，手工复测）
- `payload=262144, duration=2, ack_window=16`
- VMMU 与 TCP/UDP/QUIC 数值已重跑并记录在会话中。

## 当前已知问题
- 当前环境若不走 vdev，常见失败是 `setup_port err=-1`（无可用 DPDK ethdev）。
- 部分历史脚本（特别是全矩阵脚本）会在 QUIC 子流程上卡住，需后续收敛执行顺序与清理逻辑。

## 明日建议优先项
1. 固化“同参可复现”基准脚本（先清残留进程，再按固定端口顺序跑）。
2. 把报告输出统一成 `Gbps + pps(1024B)`。
3. 在两块 DPU 环境切换到 VFIO/直通路径，产出正式性能数据。
