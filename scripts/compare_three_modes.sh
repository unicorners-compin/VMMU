#!/usr/bin/env bash
set -euo pipefail

TX_CONTAINER="${TX_CONTAINER:-dpdk_10}"
RX_CONTAINER="${RX_CONTAINER:-dpdk_11}"
RX_IP="${RX_IP:-172.17.0.12}"
BASE_UDP_PORT="${BASE_UDP_PORT:-39400}"
BASE_TCP_PORT="${BASE_TCP_PORT:-39500}"
PAYLOAD="${PAYLOAD:-1048576}"
DURATION="${DURATION:-5}"
ACK_WINDOW="${ACK_WINDOW:-64}"
DROP_PCT="${DROP_PCT:-0}"
REPAIR_MAX_ROUNDS="${REPAIR_MAX_ROUNDS:-3}"
REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"

cd "$(dirname "$0")/.."
mkdir -p "${REPORT_DIR}"
ts="$(date +%Y-%m-%d)"
report="${REPORT_DIR}/${ts}-three-modes.md"

compile_once() {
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
}

run_mode() {
  local mode="$1"
  local idx="$2"
  local udp_port=$((BASE_UDP_PORT + idx))
  local tcp_port=$((BASE_TCP_PORT + idx))
  local envs=""
  local log="/tmp/bench_${mode}_${udp_port}.log"

  if [[ "${DROP_PCT}" -gt 0 ]]; then
    envs="FC_DROP_WRITE_PCT=${DROP_PCT} "
  fi
  sudo -n docker exec "${RX_CONTAINER}" bash -lc \
    "nohup env BENCH_LCORE=74 ${envs}/tmp/runtime_udp_server 0.0.0.0 ${udp_port} ${tcp_port} >/tmp/runtime_udp_server_${udp_port}.log 2>&1 &"
  sleep 1

  case "${mode}" in
    no_ack)
      sudo -n docker exec "${TX_CONTAINER}" bash -lc \
        "FC_SINGLE_ALLOC=1 FC_UNRELIABLE_WRITE=1 /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 0 ${ACK_WINDOW} ${DURATION}; echo RC=\$?" \
        | tee "${log}" >/dev/null
      ;;
    hybrid_no_repair)
      sudo -n docker exec "${TX_CONTAINER}" bash -lc \
        "FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_CTRL_TCP=1 FC_CTRL_TCP_PORT=${tcp_port} /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 0 ${ACK_WINDOW} ${DURATION}; echo RC=\$?" \
        | tee "${log}" >/dev/null
      ;;
    hybrid_repair)
      sudo -n docker exec "${TX_CONTAINER}" bash -lc \
        "FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_CTRL_TCP=1 FC_CTRL_TCP_PORT=${tcp_port} FC_CTRL_REPAIR=1 FC_CTRL_REPAIR_MAX_ROUNDS=${REPAIR_MAX_ROUNDS} /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 0 ${ACK_WINDOW} ${DURATION}; echo RC=\$?" \
        | tee "${log}" >/dev/null
      ;;
    *)
      echo "unknown mode: ${mode}" >&2
      exit 1
      ;;
  esac

  local rc throughput soft_fail repair_chunks repair_rounds fail_rounds
  rc="$(grep -E '^RC=' "${log}" | tail -1 | cut -d= -f2)"
  throughput="$(grep -E '^payload throughput:' "${log}" | tail -1 | sed -E 's/^payload throughput: ([0-9.]+) Gbps.*/\1/')"
  soft_fail="$(grep -E '^commit/query soft-fail rounds:' "${log}" | tail -1 | awk '{print $4}' || true)"
  repair_chunks="$(grep -E '^repair chunks:' "${log}" | tail -1 | awk '{print $3}' || true)"
  repair_rounds="$(grep -E '^repair rounds:' "${log}" | tail -1 | awk '{print $3}' || true)"
  fail_rounds="$(grep -E '^repair rounds:' "${log}" | tail -1 | awk '{print $5}' || true)"

  echo "${mode}|${rc}|${throughput:-0}|${soft_fail:-0}|${repair_chunks:-0}|${repair_rounds:-0}|${fail_rounds:-0}"
}

echo "[1/3] compile"
compile_once

echo "[2/3] run 3 modes"
r1="$(run_mode no_ack 0)"
r2="$(run_mode hybrid_no_repair 1)"
r3="$(run_mode hybrid_repair 2)"

branch="$(git rev-parse --abbrev-ref HEAD)"
commit="$(git rev-parse --short HEAD)"

echo "[3/3] write report"
cat > "${report}" <<EOF
# 三模式性能对比（自动生成）

## 基本信息
- 日期：${ts}
- 分支：\`${branch}\`
- 提交：\`${commit}\`
- payload：\`${PAYLOAD}\`
- duration：\`${DURATION}s\`
- ack_window：\`${ACK_WINDOW}\`
- drop_write_pct：\`${DROP_PCT}\`

## 结果
| mode | rc | throughput_gbps | soft_fail_rounds | repair_chunks | repair_rounds | fail_rounds |
|---|---:|---:|---:|---:|---:|---:|
| ${r1//|/ | } |
| ${r2//|/ | } |
| ${r3//|/ | } |
EOF

echo "report=${report}"
