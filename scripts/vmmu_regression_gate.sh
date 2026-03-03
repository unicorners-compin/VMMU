#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"
KEEP_ENV="${KEEP_ENV:-1}"
GATE_OVERALL="${GATE_OVERALL:-PASS}"
GATE_FAIL_CASES="${GATE_FAIL_CASES:-0}"
TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
TX_IP="${TX_IP:-10.77.0.10}"
RX_IP="${RX_IP:-10.77.0.11}"
SIM_LOG="/tmp/vmmu_regression_$(date +%Y%m%d_%H%M%S)_$$.log"

env_healthy() {
  docker inspect "${TX_CONTAINER}" >/dev/null 2>&1 || return 1
  docker inspect "${RX_CONTAINER}" >/dev/null 2>&1 || return 1
  docker exec "${TX_CONTAINER}" bash -lc "ip link show eth1 >/dev/null 2>&1" || return 1
  docker exec "${RX_CONTAINER}" bash -lc "ip link show eth1 >/dev/null 2>&1" || return 1
  docker exec "${TX_CONTAINER}" bash -lc "ping -c 1 -W 1 ${RX_IP} >/dev/null 2>&1" || return 1
  docker exec "${RX_CONTAINER}" bash -lc "ping -c 1 -W 1 ${TX_IP} >/dev/null 2>&1" || return 1
}

if [[ "${KEEP_ENV}" != "1" ]]; then
  echo "[regression] recreate env"
  bash scripts/down_vmmu_ovs_docker_env.sh || true
  bash scripts/up_vmmu_ovs_docker_env.sh
else
  if env_healthy; then
    echo "[regression] reuse existing env: ${TX_CONTAINER}, ${RX_CONTAINER}"
  else
    echo "[regression] env unhealthy, recreate"
    bash scripts/down_vmmu_ovs_docker_env.sh || true
    bash scripts/up_vmmu_ovs_docker_env.sh
  fi
fi

echo "[regression] run simulation matrix"
if ! bash scripts/run_vmmu_realnet_simulation.sh 2>&1 | tee "${SIM_LOG}"; then
  echo "[gate] FAIL: simulation script exited non-zero"
  exit 1
fi

report_path="$(sed -n 's/^report=//p' "${SIM_LOG}" | tail -1)"
if [[ -z "${report_path}" ]]; then
  echo "[gate] FAIL: report path not found in simulation output"
  echo "[gate] hint: log=${SIM_LOG}"
  exit 2
fi
if [[ ! -f "${report_path}" ]]; then
  echo "[gate] FAIL: report file missing: ${report_path}"
  exit 3
fi

overall_health="$(sed -n 's/^- overall_health: //p' "${report_path}" | tail -1)"
fail_cases="$(sed -n 's/^- fail_cases: //p' "${report_path}" | tail -1)"
warn_cases="$(sed -n 's/^- warn_cases: //p' "${report_path}" | tail -1)"

echo "[gate] report=${report_path}"
echo "[gate] overall_health=${overall_health} fail_cases=${fail_cases} warn_cases=${warn_cases}"

if [[ "${overall_health}" != "${GATE_OVERALL}" ]]; then
  echo "[gate] FAIL: overall_health=${overall_health}, expected=${GATE_OVERALL}"
  exit 4
fi
if [[ "${fail_cases}" != "${GATE_FAIL_CASES}" ]]; then
  echo "[gate] FAIL: fail_cases=${fail_cases}, expected=${GATE_FAIL_CASES}"
  exit 5
fi

echo "[gate] PASS: regression gate passed"
