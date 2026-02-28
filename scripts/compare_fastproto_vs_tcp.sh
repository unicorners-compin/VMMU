#!/usr/bin/env bash
set -euo pipefail

TX_CONTAINER="${TX_CONTAINER:-dpdk_10}"
RX_CONTAINER="${RX_CONTAINER:-dpdk_11}"
RX_IP="${RX_IP:-172.17.0.12}"
TOTAL_BYTES="${TOTAL_BYTES:-67108864}" # 64MB
REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"

UDP_PORT="${UDP_PORT:-41010}"
TCP_PORT="${TCP_PORT:-41020}"

cd "$(dirname "$0")/.."
mkdir -p "${REPORT_DIR}"
ts="$(date +%Y-%m-%d)"
report="${REPORT_DIR}/${ts}-fastproto-vs-tcp.md"

echo "[1/3] compile"
sudo -n docker cp flowcore_l2fwd_optimize_v3/fast_proto.h "${TX_CONTAINER}:/tmp/fast_proto.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/fast_proto.h "${RX_CONTAINER}:/tmp/fast_proto.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/fast_proto_tx.c "${TX_CONTAINER}:/tmp/fast_proto_tx.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/fast_proto_rx.c "${RX_CONTAINER}:/tmp/fast_proto_rx.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/tcp_fast_tx.c "${TX_CONTAINER}:/tmp/tcp_fast_tx.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/tcp_fast_rx.c "${RX_CONTAINER}:/tmp/tcp_fast_rx.c"
sudo -n docker exec "${TX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native fast_proto_tx.c $(pkg-config --cflags --libs libdpdk) -o fast_proto_tx && gcc -O3 tcp_fast_tx.c -o tcp_fast_tx'
sudo -n docker exec "${RX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native fast_proto_rx.c -o fast_proto_rx && gcc -O3 tcp_fast_rx.c -o tcp_fast_rx'

echo "[2/3] run tcp + fastproto"
sudo -n docker exec "${RX_CONTAINER}" bash -lc "nohup /tmp/tcp_fast_rx 0.0.0.0 ${TCP_PORT} >/tmp/tcp_fast_rx_${TCP_PORT}.log 2>&1 &"
sleep 1
sudo -n docker exec "${TX_CONTAINER}" bash -lc "/tmp/tcp_fast_tx ${RX_IP} ${TCP_PORT} ${TOTAL_BYTES}" | tee /tmp/cmp_tcp_fast.log >/dev/null
tcp_gbps="$(grep -E 'throughput=' /tmp/cmp_tcp_fast.log | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/' | tail -1)"

sudo -n docker exec "${RX_CONTAINER}" bash -lc "nohup /tmp/fast_proto_rx 0.0.0.0 ${UDP_PORT} >/tmp/fast_proto_rx_${UDP_PORT}.log 2>&1 &"
sleep 1
sudo -n docker exec "${TX_CONTAINER}" bash -lc "/tmp/fast_proto_tx ${RX_IP} ${UDP_PORT} ${TOTAL_BYTES}" | tee /tmp/cmp_fast_proto.log >/dev/null
fp_gbps="$(grep -E 'throughput=' /tmp/cmp_fast_proto.log | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/' | tail -1)"

echo "[3/3] write report"
branch="$(git rev-parse --abbrev-ref HEAD)"
commit="$(git rev-parse --short HEAD)"
cat > "${report}" <<EOF
# Fast Protocol vs TCP（仅传输速率）

## 基本信息
- 日期：${ts}
- 分支：\`${branch}\`
- 提交：\`${commit}\`
- 总字节数：\`${TOTAL_BYTES}\`

## 结果
| 模式 | 吞吐(Gbps) |
|---|---:|
| TCP | ${tcp_gbps:-0} |
| FastProto(UDP+NACK ranges) | ${fp_gbps:-0} |
EOF

echo "report=${report}"
