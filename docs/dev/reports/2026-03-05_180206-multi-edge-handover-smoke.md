# 多 Edge 基站接力遥控（真实容器链路）冒烟报告

日期：2026-03-05
脚本：`scripts/run_multi_edge_handover_smoke.sh`
日志：`/tmp/vmmu_multi_edge_handover/multi_edge_handover_20260305_180206.log`

## 拓扑
- Cloud：`vmmu-tx`（10.77.0.10）
- Edge-A：`vmmu-rx`（10.77.0.11）
- Edge-B：`vmmu-rx2`（10.77.0.12）
- 中间网络：OVS bridge `vmmu-br0`

## 实验动作
1. Cloud -> Edge-A（DPDK + VMMU）
2. Cloud -> Edge-B（切换）
3. Cloud -> Edge-A（切回）

三步均要求 `vmmu-api-demo 4096 dpdk` 返回 PASS。

## 结果
- `PASS: bytes=4096 epoch=1 transport=dpdk`（Edge-A）
- `PASS: bytes=4096 epoch=1 transport=dpdk`（Edge-B）
- `PASS: bytes=4096 epoch=1 transport=dpdk`（Edge-A 回切）
- `METRIC handover_steps=3`
- `PASS: multi_edge_handover_smoke`

## 结论
在真实 2-edge docker + ovs + dpdk 环境下，云端已可完成“edge-A / edge-B”切换与回切，接力控制主链路可运行。
