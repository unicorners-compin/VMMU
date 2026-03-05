#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOW_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_multi_bs_handover}"
mkdir -p "${LOG_DIR}"

TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/multi_bs_handover_${TS}.log"

echo "[multi-bs] build demo"
make -C "${FLOW_DIR}" multi-bs-handover-demo -j4 >/tmp/multi_bs_handover_build_${TS}.log 2>&1

echo "[multi-bs] run demo"
"${FLOW_DIR}/multi-bs-handover-demo" | tee "${LOG_FILE}"

grep -q '^PASS: multi_bs_handover$' "${LOG_FILE}" || {
  echo "[multi-bs] FAIL: pass marker missing"
  exit 2
}

before="$(awk -F= '/^METRIC reject_before_handover=/{print $2}' "${LOG_FILE}" | tail -1)"
after="$(awk -F= '/^METRIC reject_after_handover=/{print $2}' "${LOG_FILE}" | tail -1)"
final_line="$(awk '/^METRIC final_writer=/{print $0}' "${LOG_FILE}" | tail -1)"

if [[ -z "${before}" || -z "${after}" || -z "${final_line}" ]]; then
  echo "[multi-bs] FAIL: metric parse failed"
  exit 3
fi

awk -v v="${before}" 'BEGIN {exit !(v+0 >= 1)}' || {
  echo "[multi-bs] FAIL: reject_before_handover should be >=1"
  exit 4
}
awk -v v="${after}" 'BEGIN {exit !(v+0 >= 1)}' || {
  echo "[multi-bs] FAIL: reject_after_handover should be >=1"
  exit 5
}
echo "${final_line}" | grep -q 'final_writer=2 final_epoch=2' || {
  echo "[multi-bs] FAIL: final writer/epoch mismatch"
  exit 6
}

echo "[multi-bs] PASS: before=${before} after=${after}"
echo "[multi-bs] log=${LOG_FILE}"
