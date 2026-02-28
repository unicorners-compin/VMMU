#!/usr/bin/env bash
set -euo pipefail

TX_CONTAINER="${TX_CONTAINER:-dpdk_10}"
RX_CONTAINER="${RX_CONTAINER:-dpdk_11}"
RX_IP="${RX_IP:-172.17.0.12}"
UDP_PORT="${UDP_PORT:-39310}"
TCP_PORT="${TCP_PORT:-39311}"
PAYLOAD="${PAYLOAD:-1048576}"
DURATION="${DURATION:-5}"
ACK_WINDOW="${ACK_WINDOW:-64}"
DROP_PCT="${DROP_PCT:-5}"
REPAIR_MAX_ROUNDS="${REPAIR_MAX_ROUNDS:-3}"
REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"

cd "$(dirname "$0")/.."

mkdir -p "${REPORT_DIR}"
ts="$(date +%Y-%m-%d)"
report="${REPORT_DIR}/${ts}-repair-auto.md"
bench_log="/tmp/bench_repair_${UDP_PORT}.log"

echo "[1/4] 同步并编译..."
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.h "${RX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.c "${RX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_ctrl_tcp.h "${TX_CONTAINER}:/tmp/runtime_ctrl_tcp.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_ctrl_tcp.h "${RX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime_ctrl_tcp.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_bench.c "${TX_CONTAINER}:/tmp/runtime_udp_bench.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_server.c "${RX_CONTAINER}:/tmp/runtime_udp_server.c"
sudo -n docker exec "${TX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native -pthread -I/tmp -I/flowcore_l2fwd_optimize_v3 runtime_udp_bench.c /flowcore_l2fwd_optimize_v3/runtime_client.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_bench'
sudo -n docker exec "${RX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native -I/flowcore_l2fwd_optimize_v3 runtime_udp_server.c /flowcore_l2fwd_optimize_v3/runtime.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_server'

echo "[2/4] 启动收端（注入丢包=${DROP_PCT}%）..."
sudo -n docker exec "${RX_CONTAINER}" bash -lc \
  "nohup env BENCH_LCORE=74 FC_DROP_WRITE_PCT=${DROP_PCT} /tmp/runtime_udp_server 0.0.0.0 ${UDP_PORT} ${TCP_PORT} >/tmp/runtime_udp_server_${UDP_PORT}.log 2>&1 &"
sleep 1

echo "[3/4] 运行压测..."
sudo -n docker exec "${TX_CONTAINER}" bash -lc \
  "FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_CTRL_TCP=1 FC_CTRL_TCP_PORT=${TCP_PORT} FC_CTRL_REPAIR=1 FC_CTRL_REPAIR_MAX_ROUNDS=${REPAIR_MAX_ROUNDS} /tmp/runtime_udp_bench ${RX_IP} ${UDP_PORT} ${PAYLOAD} 0 ${ACK_WINDOW} ${DURATION}; echo RC=\$?" \
  | tee "${bench_log}"

echo "[4/4] 生成报告..."
branch="$(git rev-parse --abbrev-ref HEAD)"
commit="$(git rev-parse --short HEAD)"
rc="$(grep -E '^RC=' "${bench_log}" | tail -1 | cut -d= -f2)"
throughput="$(grep -E '^payload throughput:' "${bench_log}" | tail -1 | sed -E 's/^payload throughput: ([0-9.]+ Gbps).*/\1/')"
soft_fail="$(grep -E '^commit/query soft-fail rounds:' "${bench_log}" | tail -1 | awk '{print $4}')"
repair_chunks="$(grep -E '^repair chunks:' "${bench_log}" | tail -1 | awk '{print $3}')"
repair_rounds="$(grep -E '^repair rounds:' "${bench_log}" | tail -1 | awk '{print $3}')"
fail_rounds="$(grep -E '^repair rounds:' "${bench_log}" | tail -1 | awk '{print $5}')"

cat > "${report}" <<EOF
# 测试报告：repair 自动生成

## 1. 基本信息
- 日期：${ts}
- 分支：\`${branch}\`
- 提交：\`${commit}\`
- 发送端容器：\`${TX_CONTAINER}\`
- 接收端容器：\`${RX_CONTAINER}\`
- UDP端口 / TCP控制端口：\`${UDP_PORT} / ${TCP_PORT}\`

## 2. 测试参数
- payload_bytes：\`${PAYLOAD}\`
- ack_window：\`${ACK_WINDOW}\`
- duration_sec：\`${DURATION}\`
- \`FC_SINGLE_ALLOC=1\`
- \`FC_COMMIT_QUERY=1\`
- \`FC_CTRL_TCP=1\`
- \`FC_CTRL_REPAIR=1\`
- \`FC_CTRL_REPAIR_MAX_ROUNDS=${REPAIR_MAX_ROUNDS}\`
- 收端注入：\`FC_DROP_WRITE_PCT=${DROP_PCT}\`

## 3. 结果摘要
- RC：\`${rc}\`
- payload throughput：\`${throughput}\`
- commit/query soft-fail rounds：\`${soft_fail}\`
- repair chunks：\`${repair_chunks}\`
- repair rounds：\`${repair_rounds}\`
- fail_rounds：\`${fail_rounds}\`

## 4. 判定
- $( [ "${rc}" = "0" ] && echo "通过" || echo "失败" )
EOF

echo "report=${report}"
