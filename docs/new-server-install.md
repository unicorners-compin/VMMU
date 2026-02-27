# 新服务器部署说明（VMMU / Flowcore Runtime）

本文用于在一台新的 Linux 服务器上部署本项目，并完成 `dpdk_10 -> dpdk_11` 的功能与性能验证。

## 1. 目标与范围
- 拉取最新代码并切到开发分支。
- 在 `dpdk_10` 与 `dpdk_11` 容器中同步并编译 runtime 相关代码。
- 验证可靠写与不可靠写（类 UDP）两条路径：
  - 可靠：`remote_malloc + remote_write + remote_free`
  - 不可靠：`remote_malloc + remote_write_unreliable + remote_free`

## 2. 前置条件
- 操作系统：Ubuntu 20.04+/22.04+（或兼容发行版）。
- 已安装并可使用：`git`、`docker`、`sudo`、`gh`（可选）。
- 当前用户可免密执行 `sudo docker ...`。
- 服务器中已存在并启动两个容器：`dpdk_10`、`dpdk_11`。
- 容器内已安装 DPDK 依赖（`pkg-config --libs libdpdk` 可用）。

## 3. 代码拉取
```bash
cd /home/zyren/temp
git clone https://github.com/Computing-in-Network/VMMU.git
cd VMMU
git checkout feature/2-session-and-req-model
git pull --ff-only
```

## 4. 检查容器状态
```bash
sudo -n docker ps --format '{{.Names}} {{.Status}}' | grep -E 'dpdk_10|dpdk_11'
```

若容器不存在，请先在目标机器按你们既有方式创建并启动容器网络拓扑。

## 5. 同步代码到容器
```bash
# 发送端/接收端都需要同步 runtime 代码
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.h dpdk_10:/flowcore_l2fwd_optimize_v3/runtime.h
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.c dpdk_10:/flowcore_l2fwd_optimize_v3/runtime.c
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.h dpdk_10:/flowcore_l2fwd_optimize_v3/runtime_client.h
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.c dpdk_10:/flowcore_l2fwd_optimize_v3/runtime_client.c

sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.h dpdk_11:/flowcore_l2fwd_optimize_v3/runtime.h
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.c dpdk_11:/flowcore_l2fwd_optimize_v3/runtime.c
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.h dpdk_11:/flowcore_l2fwd_optimize_v3/runtime_client.h
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.c dpdk_11:/flowcore_l2fwd_optimize_v3/runtime_client.c
```

## 6. 容器内编译 flowcore
```bash
sudo -n docker exec dpdk_10 bash -lc 'cd /flowcore_l2fwd_optimize_v3 && make -j2'
sudo -n docker exec dpdk_11 bash -lc 'cd /flowcore_l2fwd_optimize_v3 && make -j2'
```

## 7. 最小功能验证（建议）
以 `dpdk_10` 为例运行基础测试：
```bash
sudo -n docker exec dpdk_10 bash -lc '
  cd /tmp && \
  gcc -O2 -I/flowcore_l2fwd_optimize_v3 runtime_e2e_test.c /flowcore_l2fwd_optimize_v3/runtime.c /flowcore_l2fwd_optimize_v3/runtime_client.c $(pkg-config --cflags --libs libdpdk) -o runtime_e2e_test && \
  ./runtime_e2e_test'
```

预期关键输出：`PASS: malloc/write/read/free e2e ok`

## 8. 启动双端 UDP benchmark（端到端）
### 8.1 拷贝并编译 benchmark
```bash
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_server.c dpdk_11:/tmp/runtime_udp_server.c
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_bench.c dpdk_10:/tmp/runtime_udp_bench.c

sudo -n docker exec dpdk_11 bash -lc 'cd /tmp && gcc -O3 -march=native -I/flowcore_l2fwd_optimize_v3 runtime_udp_server.c /flowcore_l2fwd_optimize_v3/runtime.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_server'
sudo -n docker exec dpdk_10 bash -lc 'cd /tmp && gcc -O3 -march=native -I/flowcore_l2fwd_optimize_v3 runtime_udp_bench.c /flowcore_l2fwd_optimize_v3/runtime_client.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_bench'
```

### 8.2 启动接收端服务（dpdk_11）
```bash
sudo -n docker exec dpdk_11 bash -lc '
  for p in $(ps -eo pid,comm | awk "\$2==\"runtime_udp_ser\"{print \$1}"); do kill -9 $p; done; \
  nohup env BENCH_LCORE=74 /tmp/runtime_udp_server 0.0.0.0 39090 >/tmp/runtime_udp_server.log 2>&1 &'
```

### 8.3 发送端压测（dpdk_10）
`172.17.0.12` 需替换为 `dpdk_11` 实际 IP。

可靠写：
```bash
sudo -n docker exec dpdk_10 bash -lc '/tmp/runtime_udp_bench 172.17.0.12 39090 1048576 200 64'
```

不可靠写（类 UDP）：
```bash
sudo -n docker exec dpdk_10 bash -lc 'FC_UNRELIABLE_WRITE=1 /tmp/runtime_udp_bench 172.17.0.12 39090 1048576 200 64'
```

输出中会包含：
- payload 吞吐（Gbps/Mpps）
- wire 吞吐（tx/rx）
- runtime 统计（retry/timeout/retx）
- 当前模式（reliable 或 unreliable）

## 9. 10分钟稳定性测试
项目已提供一键脚本：
```bash
cd /home/zyren/temp/VMMU
./scripts/runtime_stability_10min.sh
```

默认参数：
- `PAYLOAD=1048576`
- `DURATION=600`
- `ACK_WINDOWS="16 64"`

可覆盖示例：
```bash
DURATION=300 ACK_WINDOWS='32 64' PAYLOAD=2097152 ./scripts/runtime_stability_10min.sh
```

报告输出目录：`/tmp/runtime_stability_report/`

## 10. CPU 绑定建议
- 当前环境建议使用 70 号核之后运行 DPDK（避免与 SRv6 仿真抢核）。
- 例如：`dpdk_10` 侧优先 `70-73`，`dpdk_11` 侧优先 `74-77`。
- 若 EAL 报 `Cannot set affinity`，请先检查容器 `Cpus_allowed_list`：
```bash
sudo -n docker exec dpdk_10 bash -lc 'grep Cpus_allowed_list /proc/self/status'
sudo -n docker exec dpdk_11 bash -lc 'grep Cpus_allowed_list /proc/self/status'
```

## 11. 常见问题
- `FAIL: eal init / Cannot set affinity`：lcore 不在容器可用 CPU 列表。
- `timeout err=-2`：检查接收端是否在监听端口、容器网络是否连通。
- `remote malloc err=7`：`EREPLAY`，通常是 session/req 序列问题；建议重启 bench 进程或更换 session。
- benchmark 结果波动：优先排查是否与其它仿真/业务进程共享同核。

## 12. 推荐验收顺序
1. 先跑 `runtime_e2e_test`（功能通）。
2. 再跑 `runtime_udp_bench` 可靠模式（稳定性通）。
3. 再跑 `FC_UNRELIABLE_WRITE=1`（不可靠高吞吐路径）。
4. 最后执行 `runtime_stability_10min.sh` 形成长期报告。
