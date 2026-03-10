#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOW_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"

TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
TX_BIN="${FLOW_DIR}/vmmu-api-demo"
RX_BIN="${FLOW_DIR}/runtime-dpdk-server"
BYTES="${BYTES:-4096}"
EAL_ARGS="${VMMU_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci}"
BENCH_LCORE="${BENCH_LCORE:-1}"
LD_PATH="${LD_LIBRARY_PATH_DPDK:-/usr/local/lib/x86_64-linux-gnu}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

require_file() {
  local f="$1"
  if [[ ! -f "${f}" ]]; then
    echo "missing file: ${f}" >&2
    exit 1
  fi
}

kill_server() {
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    "pids=\$(ps -eo pid,comm | awk '\$2==\"runtime-dpdk-se\"{print \$1}'); \
     [ -z \"\$pids\" ] || kill -TERM \$pids; \
     sleep 1; \
     pids=\$(ps -eo pid,comm | awk '\$2==\"runtime-dpdk-se\"{print \$1}'); \
     [ -z \"\$pids\" ] || kill -KILL \$pids; true"
}

run_one() {
  local carrier="$1"
  local log="/tmp/runtime_dpdk_${carrier}_3proto.log"

  echo "[case] ${carrier}"
  kill_server
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    "cd /flowcore_l2fwd_optimize_v3 && \
     LD_LIBRARY_PATH='${LD_PATH}' \
     BENCH_LCORE='${BENCH_LCORE}' \
     VMMU_DPDK_EAL_ARGS='${EAL_ARGS}' \
     VMMU_DPDK_DST_MAC='${RX_MAC}' \
     nohup stdbuf -oL -eL ./runtime-dpdk-server >'${log}' 2>&1 &"
  sleep 1

  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    "cd /flowcore_l2fwd_optimize_v3 && \
     LD_LIBRARY_PATH='${LD_PATH}' \
     BENCH_LCORE='${BENCH_LCORE}' \
     VMMU_DPDK_EAL_ARGS='${EAL_ARGS}' \
     VMMU_DPDK_DST_MAC='${RX_MAC}' \
     VMMU_DPDK_CARRIER='${carrier}' \
     ./vmmu-api-demo '${BYTES}' dpdk"

  kill_server
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc "tail -n 20 '${log}'"
}

main() {
  require_file "${TX_BIN}"
  require_file "${RX_BIN}"

  "${DOCKER_CMD[@]}" inspect "${TX_CONTAINER}" >/dev/null
  "${DOCKER_CMD[@]}" inspect "${RX_CONTAINER}" >/dev/null

  "${DOCKER_CMD[@]}" cp "${TX_BIN}" "${TX_CONTAINER}:/flowcore_l2fwd_optimize_v3/vmmu-api-demo"
  "${DOCKER_CMD[@]}" cp "${RX_BIN}" "${RX_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime-dpdk-server"

  RX_MAC="$("${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc "cat /sys/class/net/eth1/address")"
  export RX_MAC

  run_one ipv4
  run_one ipv6
  run_one srv6

  echo "[result] PASS: ipv4/ipv6/srv6"
}

main "$@"
