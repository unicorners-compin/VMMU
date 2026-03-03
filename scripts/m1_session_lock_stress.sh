#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

LOOPS="${LOOPS:-10}"
REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_m1_stress}"
KEEP_ENV="${KEEP_ENV:-1}"
FAIL_PATTERNS="${FAIL_PATTERNS:-Segmentation fault|PANIC|FATAL|ASSERT|AddressSanitizer|runtime_rc_}"

mkdir -p "${LOG_DIR}"
mkdir -p "${REPORT_DIR}"

echo "[m1-stress] loops=${LOOPS} keep_env=${KEEP_ENV} log_dir=${LOG_DIR}"

pass_cnt=0
for i in $(seq 1 "${LOOPS}"); do
  ts="$(date +%Y%m%d_%H%M%S)"
  log="${LOG_DIR}/loop_${i}_${ts}.log"
  echo
  echo "[m1-stress] loop ${i}/${LOOPS} start"

  set +e
  KEEP_ENV="${KEEP_ENV}" \
  PROFILES=baseline \
  DURATION=1 \
  RUNS_PER_CASE=1 \
  ACK_WINDOW=16 \
  PAYLOAD=262144 \
  BASELINE_PROFILE=custom \
  CASE_TIMEOUT_SEC=25 \
  make -C "${ROOT_DIR}" vmmu-regression >"${log}" 2>&1
  rc=$?
  set -e

  if [[ "${rc}" -ne 0 ]]; then
    echo "[m1-stress] FAIL: loop ${i} exit_code=${rc} log=${log}"
    tail -n 80 "${log}" || true
    exit "${rc}"
  fi

  if grep -E -q "${FAIL_PATTERNS}" "${log}"; then
    echo "[m1-stress] FAIL: loop ${i} matched fail patterns, log=${log}"
    grep -E "${FAIL_PATTERNS}" "${log}" | tail -n 30 || true
    exit 2
  fi

  report_path="$(sed -n 's/^report=//p' "${log}" | tail -1)"
  if [[ -z "${report_path}" || ! -f "${report_path}" ]]; then
    echo "[m1-stress] FAIL: report missing in loop ${i}, log=${log}"
    exit 3
  fi

  overall="$(sed -n 's/^- overall_health: //p' "${report_path}" | tail -1)"
  fail_cases="$(sed -n 's/^- fail_cases: //p' "${report_path}" | tail -1)"
  if [[ "${overall}" != "PASS" || "${fail_cases}" != "0" ]]; then
    echo "[m1-stress] FAIL: loop ${i} overall=${overall} fail_cases=${fail_cases} report=${report_path}"
    exit 4
  fi

  pass_cnt=$((pass_cnt + 1))
  echo "[m1-stress] PASS: loop ${i}/${LOOPS} report=${report_path}"
done

echo
echo "[m1-stress] done: pass=${pass_cnt}/${LOOPS}"
