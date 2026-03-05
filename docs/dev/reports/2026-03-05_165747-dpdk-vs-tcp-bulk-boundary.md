# DPDK vs TCP 大包能力边界实测

日期：2026-03-05

## 环境与口径
- 路径：`vmmu-tx -> vmmu-rx`（同机 docker + ovs）
- DPDK 口径：`vmmu-api-demo` 语义路径（store/commit/wait）
- TCP 口径：`tcp_fast_tx/tcp_fast_rx` 连续传输
- 场景：`baseline`、`wan`
- 数据量：`1MB / 4MB / 16MB`

## 原始结果（CSV）
来源：`/tmp/vmmu_dpdk_vs_tcp_matrix_20260305_165747.csv`

| profile | type | bytes | elapsed_s | throughput_mbps |
|---|---|---:|---:|---:|
| baseline | dpdk | 1048576 | 6.54 | 1.283 |
| baseline | tcp | 1048576 | 0.09 | 93.207 |
| baseline | dpdk | 4194304 | 25.29 | 1.327 |
| baseline | tcp | 4194304 | 0.09 | 372.827 |
| baseline | dpdk | 16777216 | 100.44 | 1.336 |
| baseline | tcp | 16777216 | 0.09 | 1491.308 |
| wan | dpdk | 1048576 | 9.55 | 0.878 |
| wan | tcp | 1048576 | 0.39 | 21.509 |
| wan | dpdk | 4194304 | 25.38 | 1.322 |
| wan | tcp | 4194304 | 0.46 | 72.944 |
| wan | dpdk | 16777216 | 100.78 | 1.332 |
| wan | tcp | 16777216 | 1.16 | 115.705 |

## 结论（能力边界）
1. 当前 `vmmu-api` 语义路径不适合作为大容量数据主通道。
2. 在该实测口径下，大包吞吐明显低于 TCP。
3. 论文主线应定位为“控制语义接口能力”，而非“数据通道吞吐替代”。
