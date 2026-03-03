# 本机复现：DPDK + Docker + OVS（独立新环境）

本流程不会依赖现有运行中的 `an-node*` 容器，会新拉起一组 `vmmu-*` 容器和新的 OVS bridge。

## 1. 拉起环境

```bash
cd /home/zyren/VMMU
bash scripts/up_vmmu_ovs_docker_env.sh
```

默认资源：
- OVS bridge: `vmmu-br0`
- TX 容器: `vmmu-tx` (`10.77.0.10/24`)
- RX 容器: `vmmu-rx` (`10.77.0.11/24`)
- 镜像: `docker-an-node5:latest`

## 2. 运行 VMMU 烟测

```bash
cd /home/zyren/VMMU
bash scripts/smoke_vmmu_runtime.sh
```

可选参数示例：

```bash
TX_CONTAINER=vmmu-tx RX_CONTAINER=vmmu-rx RX_IP=10.77.0.11 DURATION=20 ACK_WINDOWS="16 64" \
bash scripts/smoke_vmmu_runtime.sh
```

## 3. 清理环境

```bash
cd /home/zyren/VMMU
bash scripts/down_vmmu_ovs_docker_env.sh
```

