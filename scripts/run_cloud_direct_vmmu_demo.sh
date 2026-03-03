#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOWCORE_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_cloud_direct}"
mkdir -p "${LOG_DIR}"

UAVS="${UAVS:-8}"
ROUNDS="${ROUNDS:-200}"
MAX_AVG_US="${MAX_AVG_US:-3000}"
MAX_LAT_US="${MAX_LAT_US:-10000}"
MIN_COMMIT_PCT="${MIN_COMMIT_PCT:-99.90}"

TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/cloud_direct_${TS}.log"

echo "[cloud-direct] build demo"
make -C "${FLOWCORE_DIR}" cloud-direct-vmmu-demo -j4 >/tmp/cloud_direct_build_${TS}.log 2>&1

echo "[cloud-direct] run demo uavs=${UAVS} rounds=${ROUNDS}"
"${FLOWCORE_DIR}/cloud-direct-vmmu-demo" "${UAVS}" "${ROUNDS}" | tee "${LOG_FILE}"

avg_us="$(awk -F= '/^METRIC control_latency_avg_us=/{print $2}' "${LOG_FILE}" | tail -1)"
max_us="$(awk -F= '/^METRIC control_latency_max_us=/{print $2}' "${LOG_FILE}" | tail -1)"
commit_rate="$(awk -F= '/^METRIC commit_success_rate=/{print $2}' "${LOG_FILE}" | tail -1)"

if [[ -z "${avg_us}" || -z "${max_us}" || -z "${commit_rate}" ]]; then
  echo "[cloud-direct] FAIL: metric parse failed, log=${LOG_FILE}"
  exit 2
fi

awk -v v="${avg_us}" -v max="${MAX_AVG_US}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[cloud-direct] FAIL: control_latency_avg_us=${avg_us} > ${MAX_AVG_US}"
  exit 3
}
awk -v v="${max_us}" -v max="${MAX_LAT_US}" 'BEGIN {exit !(v+0 <= max+0)}' || {
  echo "[cloud-direct] FAIL: control_latency_max_us=${max_us} > ${MAX_LAT_US}"
  exit 4
}
awk -v v="${commit_rate}" -v min="${MIN_COMMIT_PCT}" 'BEGIN {exit !(v+0 >= min+0)}' || {
  echo "[cloud-direct] FAIL: commit_success_rate=${commit_rate} < ${MIN_COMMIT_PCT}"
  exit 5
}

echo "[cloud-direct] PASS: avg=${avg_us}us max=${max_us}us commit=${commit_rate}%"
echo "[cloud-direct] log=${LOG_FILE}"
