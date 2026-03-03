#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOWCORE_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_multi_uav}"
mkdir -p "${LOG_DIR}"

UAVS="${UAVS:-8}"
ROUNDS="${ROUNDS:-200}"
CELLS="${CELLS:-32}"

MIN_SUCCESS_PCT="${MIN_SUCCESS_PCT:-99.90}"
MAX_P99_US="${MAX_P99_US:-5000}"
MAX_FINAL_CONFLICT_RATE="${MAX_FINAL_CONFLICT_RATE:-0.000001}"

TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/multi_uav_${TS}.log"

echo "[multi-uav] build demo"
make -C "${FLOWCORE_DIR}" msmp-multi-uav-demo -j4 >/tmp/multi_uav_build_${TS}.log 2>&1

echo "[multi-uav] run demo uavs=${UAVS} rounds=${ROUNDS} cells=${CELLS}"
"${FLOWCORE_DIR}/msmp-multi-uav-demo" "${UAVS}" "${ROUNDS}" "${CELLS}" | tee "${LOG_FILE}"

success="$(awk -F= '/^METRIC decision_success_rate=/{print $2}' "${LOG_FILE}" | tail -1)"
p99="$(awk -F= '/^METRIC p99_loop_us=/{print $2}' "${LOG_FILE}" | tail -1)"
final_conflict="$(awk -F= '/^METRIC final_conflict_rate=/{print $2}' "${LOG_FILE}" | tail -1)"

if [[ -z "${success}" || -z "${p99}" || -z "${final_conflict}" ]]; then
  echo "[multi-uav] FAIL: metric parse failed, log=${LOG_FILE}"
  exit 2
fi

awk -v v="${success}" -v min="${MIN_SUCCESS_PCT}" 'BEGIN {exit !(v+0 >= min+0)}' || {
  echo "[multi-uav] FAIL: decision_success_rate=${success} < ${MIN_SUCCESS_PCT}"
  exit 3
}

awk -v v="${p99}" -v max="${MAX_P99_US}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[multi-uav] FAIL: p99_loop_us=${p99} > ${MAX_P99_US}"
  exit 4
}

awk -v v="${final_conflict}" -v max="${MAX_FINAL_CONFLICT_RATE}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[multi-uav] FAIL: final_conflict_rate=${final_conflict} > ${MAX_FINAL_CONFLICT_RATE}"
  exit 5
}

echo "[multi-uav] PASS: success=${success} p99=${p99}us final_conflict_rate=${final_conflict}"
echo "[multi-uav] log=${LOG_FILE}"
