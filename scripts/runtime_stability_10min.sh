#!/usr/bin/env bash
set -euo pipefail

TX_CONTAINER="${TX_CONTAINER:-dpdk_10}"
RX_CONTAINER="${RX_CONTAINER:-dpdk_11}"
RX_IP="${RX_IP:-172.17.0.12}"
PORT="${PORT:-39090}"
PAYLOAD="${PAYLOAD:-1048576}"
DURATION="${DURATION:-600}"
ACK_WINDOWS="${ACK_WINDOWS:-16 64}"
REPORT_DIR="${REPORT_DIR:-/tmp/runtime_stability_report}"

mkdir -p "${REPORT_DIR}"
ts="$(date +%Y%m%d_%H%M%S)"
report="${REPORT_DIR}/runtime_stability_${ts}.txt"

echo "== Runtime 10分钟稳定性测试 ==" | tee -a "${report}"
echo "tx=${TX_CONTAINER} rx=${RX_CONTAINER} rx_ip=${RX_IP} port=${PORT}" | tee -a "${report}"
echo "payload=${PAYLOAD} duration=${DURATION}s windows=${ACK_WINDOWS}" | tee -a "${report}"

sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.h "${TX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime_client.h"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_client.c "${TX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime_client.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime.c "${RX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_bench.c "${TX_CONTAINER}:/tmp/runtime_udp_bench.c"
sudo -n docker cp flowcore_l2fwd_optimize_v3/runtime_udp_server.c "${RX_CONTAINER}:/tmp/runtime_udp_server.c"

sudo -n docker exec "${TX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native -I/flowcore_l2fwd_optimize_v3 runtime_udp_bench.c /flowcore_l2fwd_optimize_v3/runtime_client.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_bench'
sudo -n docker exec "${RX_CONTAINER}" bash -lc \
  'cd /tmp && gcc -O3 -march=native -I/flowcore_l2fwd_optimize_v3 runtime_udp_server.c /flowcore_l2fwd_optimize_v3/runtime.c $(pkg-config --cflags --libs libdpdk) -o runtime_udp_server'

sudo -n docker exec "${RX_CONTAINER}" bash -lc \
  "for p in \$(ps -eo pid,comm | awk '\$2==\"runtime_udp_ser\"{print \$1}'); do kill -9 \$p; done; nohup env BENCH_LCORE=74 /tmp/runtime_udp_server 0.0.0.0 ${PORT} >/tmp/runtime_udp_server.log 2>&1 &"
sleep 1

for w in ${ACK_WINDOWS}; do
  echo "" | tee -a "${report}"
  echo "-- ack_window=${w} --" | tee -a "${report}"
  out_file="${REPORT_DIR}/bench_w${w}_${ts}.log"
  sudo -n docker exec "${TX_CONTAINER}" bash -lc \
    "/tmp/runtime_udp_bench ${RX_IP} ${PORT} ${PAYLOAD} 1 ${w} ${DURATION}" | tee "${out_file}"
  cat "${out_file}" >> "${report}"
  tx_cpu="$(sudo -n docker top "${TX_CONTAINER}" -eo pid,pcpu,comm,args | awk '/runtime_udp_bench/ {sum+=$2;n++} END {if(n==0) print 0; else printf "%.2f", sum/n}')"
  rx_cpu="$(sudo -n docker top "${RX_CONTAINER}" -eo pid,pcpu,comm,args | awk '/runtime_udp_server/ {sum+=$2;n++} END {if(n==0) print 0; else printf "%.2f", sum/n}')"
  echo "cpu_snapshot: tx=${tx_cpu}% rx=${rx_cpu}%" | tee -a "${report}"
done

echo "" | tee -a "${report}"
echo "report=${report}"
