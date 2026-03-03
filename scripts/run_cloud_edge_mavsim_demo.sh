#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOWCORE_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_cloud_edge_mavsim}"
mkdir -p "${LOG_DIR}"

UAVS="${UAVS:-8}"
ROUNDS="${ROUNDS:-200}"
EDGE_HZ="${EDGE_HZ:-100000}"
MIN_CMD_PCT="${MIN_CMD_PCT:-99.90}"
MIN_FRAME_PCT="${MIN_FRAME_PCT:-99.90}"
MAX_E2E_P99_US="${MAX_E2E_P99_US:-5000}"

TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/cloud_edge_mavsim_${TS}.log"

echo "[cloud-edge-mavsim] build demo"
make -C "${FLOWCORE_DIR}" cloud-edge-mavsim-demo -j4 >/tmp/cloud_edge_mavsim_build_${TS}.log 2>&1

echo "[cloud-edge-mavsim] run demo uavs=${UAVS} rounds=${ROUNDS} edge_hz=${EDGE_HZ}"
"${FLOWCORE_DIR}/cloud-edge-mavsim-demo" "${UAVS}" "${ROUNDS}" "${EDGE_HZ}" | tee "${LOG_FILE}"

cmd_rate="$(awk -F= '/^METRIC cmd_success_rate=/{print $2}' "${LOG_FILE}" | tail -1)"
frame_rate="$(awk -F= '/^METRIC mavsim_frame_ok_rate=/{print $2}' "${LOG_FILE}" | tail -1)"
p99="$(awk -F= '/^METRIC e2e_latency_p99_us=/{print $2}' "${LOG_FILE}" | tail -1)"

if [[ -z "${cmd_rate}" || -z "${frame_rate}" || -z "${p99}" ]]; then
  echo "[cloud-edge-mavsim] FAIL: metric parse failed, log=${LOG_FILE}"
  exit 2
fi

awk -v v="${cmd_rate}" -v min="${MIN_CMD_PCT}" 'BEGIN {exit !(v+0 >= min+0)}' || {
  echo "[cloud-edge-mavsim] FAIL: cmd_success_rate=${cmd_rate} < ${MIN_CMD_PCT}"
  exit 3
}
awk -v v="${frame_rate}" -v min="${MIN_FRAME_PCT}" 'BEGIN {exit !(v+0 >= min+0)}' || {
  echo "[cloud-edge-mavsim] FAIL: mavsim_frame_ok_rate=${frame_rate} < ${MIN_FRAME_PCT}"
  exit 4
}
awk -v v="${p99}" -v max="${MAX_E2E_P99_US}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[cloud-edge-mavsim] FAIL: e2e_latency_p99_us=${p99} > ${MAX_E2E_P99_US}"
  exit 5
}

echo "[cloud-edge-mavsim] PASS: cmd=${cmd_rate}% frame=${frame_rate}% p99=${p99}us"
echo "[cloud-edge-mavsim] log=${LOG_FILE}"
