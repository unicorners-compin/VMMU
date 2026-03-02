# VMMU DPDK E2E Runbook（1088B 固定 ABI）

## 前提
- 已有可用 DPDK 端口（`rte_eth_dev_count_avail() > 0`）。
- 客户端与服务端可二层互通。
- 固定协议：`reg0(64B) + reg1..reg16(1024B) = 1088B`。

## 编译
```bash
cd flowcore_l2fwd_optimize_v3
make runtime-dpdk-server vmmu-api-demo -j4
```

## 服务端（对端 runtime）
```bash
export VMMU_DPDK_PORT=0
export VMMU_DPDK_RXQ=0
export VMMU_DPDK_TXQ=0
export VMMU_DPDK_ETHER_TYPE=0x88B5
export VMMU_DPDK_DST_MAC=02:11:22:33:44:55
# 可选：追加EAL参数（如vdev）
# export VMMU_DPDK_EAL_ARGS="--vdev=..."
./runtime-dpdk-server
```

说明：
- `VMMU_DPDK_DST_MAC` 是服务端发送回复包时使用的源 MAC（建议填写本机该端口 MAC）。

## 客户端（vmmu 语义调用）
```bash
export VMMU_DPDK_PORT=0
export VMMU_DPDK_RXQ=0
export VMMU_DPDK_TXQ=0
export VMMU_DPDK_ETHER_TYPE=0x88B5
export VMMU_DPDK_DST_MAC=<SERVER_PORT_MAC>
# 可选：追加EAL参数（如vdev）
# export VMMU_DPDK_EAL_ARGS="--vdev=..."
./vmmu-api-demo 4096 dpdk
```

成功判据：
- 输出 `PASS: bytes=... epoch=... transport=dpdk`

## 常见失败
- `FAIL: setup_dpdk_port err=-1`
  - 当前环境无可用 DPDK ethdev 端口（需绑定/配置端口）。
- 无物理端口时可尝试 `VMMU_DPDK_EAL_ARGS` 提供 vdev（具体参数按你的 DPDK 版本/驱动支持）。

## 已验证的容器内 vdev 方案（docker+ovs 场景）
当容器里只有 `eth1`（veth）且无 PCI 直通时，可用：

服务端（vmmu-rx）：
```bash
VMMU_DPDK_PORT=0 \
VMMU_DPDK_RXQ=0 \
VMMU_DPDK_TXQ=0 \
VMMU_DPDK_ETHER_TYPE=0x88B5 \
VMMU_DPDK_DST_MAC=<RX_ETH1_MAC> \
VMMU_DPDK_EAL_ARGS='--vdev=net_af_packet0,iface=eth1 --no-pci' \
./runtime-dpdk-server
```

客户端（vmmu-tx）：
```bash
VMMU_DPDK_PORT=0 \
VMMU_DPDK_RXQ=0 \
VMMU_DPDK_TXQ=0 \
VMMU_DPDK_ETHER_TYPE=0x88B5 \
VMMU_DPDK_DST_MAC=<RX_ETH1_MAC> \
VMMU_DPDK_EAL_ARGS='--vdev=net_af_packet0,iface=eth1 --no-pci' \
./vmmu-api-demo 4096 dpdk
```

预期：
- 客户端输出 `PASS: ... transport=dpdk`。
- `FAIL: vmmu_wait err=-110 (timeout)`
  - 服务端未启动、MAC 错误、或二层不通。
