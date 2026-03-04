#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOWCORE_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_cloud_edge_controller}"
mkdir -p "${LOG_DIR}"

UAVS="${UAVS:-8}"
ROUNDS="${ROUNDS:-200}"
MODE="${MODE:-mock}"
PEER_IP4="${PEER_IP4:-127.0.0.1}"
UDP_PORT="${UDP_PORT:-9000}"
SLEEP_US="${SLEEP_US:-0}"

MAX_LOOP_US="${MAX_LOOP_US:-5000}"
MIN_WRITE_OK="${MIN_WRITE_OK:-1}"

TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/cloud_edge_controller_${TS}.log"

echo "[cloud-edge-controller] build demo"
make -C "${FLOWCORE_DIR}" cloud-edge-memory-controller-demo -j4 >/tmp/cloud_edge_controller_build_${TS}.log 2>&1

echo "[cloud-edge-controller] run mode=${MODE} uavs=${UAVS} rounds=${ROUNDS} peer=${PEER_IP4}:${UDP_PORT}"
"${FLOWCORE_DIR}/cloud-edge-memory-controller-demo" \
  "${UAVS}" "${ROUNDS}" "${MODE}" "${PEER_IP4}" "${UDP_PORT}" "${SLEEP_US}" | tee "${LOG_FILE}"

loop_max="$(awk -F= '/^METRIC loop_max_us=/{print $2}' "${LOG_FILE}" | tail -1)"
write_ok="$(awk -F= '/^METRIC write_ok=/{print $2}' "${LOG_FILE}" | tail -1)"

if [[ -z "${loop_max}" || -z "${write_ok}" ]]; then
  echo "[cloud-edge-controller] FAIL: metric parse failed, log=${LOG_FILE}"
  exit 2
fi

awk -v v="${loop_max}" -v max="${MAX_LOOP_US}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[cloud-edge-controller] FAIL: loop_max_us=${loop_max} > ${MAX_LOOP_US}"
  exit 3
}
awk -v v="${write_ok}" -v min="${MIN_WRITE_OK}" 'BEGIN {exit !(v+0 >= min+0)}' || {
  echo "[cloud-edge-controller] FAIL: write_ok=${write_ok} < ${MIN_WRITE_OK}"
  exit 4
}

echo "[cloud-edge-controller] PASS: write_ok=${write_ok} loop_max_us=${loop_max}"
echo "[cloud-edge-controller] log=${LOG_FILE}"
