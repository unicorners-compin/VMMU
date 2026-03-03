#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

FLOWCORE_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_api_contract_gate}"

DEMO_BYTES="${DEMO_BYTES:-4096}"
DEMO_TRANSPORT="${DEMO_TRANSPORT:-mock}"
DEMO_PASS_PATTERN="${DEMO_PASS_PATTERN:-PASS: bytes=${DEMO_BYTES} epoch=1 transport=${DEMO_TRANSPORT}}"

KEEP_ENV="${KEEP_ENV:-1}"
PROFILES="${PROFILES:-baseline}"
DURATION="${DURATION:-1}"
RUNS_PER_CASE="${RUNS_PER_CASE:-1}"
ACK_WINDOW="${ACK_WINDOW:-16}"
PAYLOAD="${PAYLOAD:-262144}"
BASELINE_PROFILE="${BASELINE_PROFILE:-custom}"
CASE_TIMEOUT_SEC="${CASE_TIMEOUT_SEC:-25}"

LOOPS="${LOOPS:-10}"

mkdir -p "${LOG_DIR}"

ts="$(date +%Y%m%d_%H%M%S)"
build_log="${LOG_DIR}/01_build_${ts}.log"
demo_log="${LOG_DIR}/02_demo_${ts}.log"
reg_log="${LOG_DIR}/03_regression_${ts}.log"
stress_log="${LOG_DIR}/04_stress_${ts}.log"

echo "[contract-v1] step1: build demo and runtime server"
if ! make -C "${FLOWCORE_DIR}" vmmu-api-demo runtime-dpdk-server -j4 >"${build_log}" 2>&1; then
  echo "[contract-v1] FAIL: build failed, log=${build_log}"
  tail -n 80 "${build_log}" || true
  exit 1
fi
echo "[contract-v1] PASS: build ok"

echo "[contract-v1] step2: run local semantic demo"
if ! (cd "${FLOWCORE_DIR}" && ./vmmu-api-demo "${DEMO_BYTES}" "${DEMO_TRANSPORT}") >"${demo_log}" 2>&1; then
  echo "[contract-v1] FAIL: demo failed, log=${demo_log}"
  tail -n 80 "${demo_log}" || true
  exit 2
fi
if ! grep -F -q "${DEMO_PASS_PATTERN}" "${demo_log}"; then
  echo "[contract-v1] FAIL: demo pass pattern missing"
  echo "[contract-v1] expected=${DEMO_PASS_PATTERN}"
  tail -n 80 "${demo_log}" || true
  exit 3
fi
echo "[contract-v1] PASS: demo semantic check ok"

echo "[contract-v1] step3: run docker/ovs regression gate"
if ! KEEP_ENV="${KEEP_ENV}" \
  PROFILES="${PROFILES}" \
  DURATION="${DURATION}" \
  RUNS_PER_CASE="${RUNS_PER_CASE}" \
  ACK_WINDOW="${ACK_WINDOW}" \
  PAYLOAD="${PAYLOAD}" \
  BASELINE_PROFILE="${BASELINE_PROFILE}" \
  CASE_TIMEOUT_SEC="${CASE_TIMEOUT_SEC}" \
  make -C "${ROOT_DIR}" vmmu-regression >"${reg_log}" 2>&1; then
  echo "[contract-v1] FAIL: vmmu-regression failed, log=${reg_log}"
  tail -n 120 "${reg_log}" || true
  exit 4
fi
if ! grep -F -q "[gate] PASS: regression gate passed" "${reg_log}"; then
  echo "[contract-v1] FAIL: regression pass marker missing, log=${reg_log}"
  tail -n 120 "${reg_log}" || true
  exit 5
fi
echo "[contract-v1] PASS: regression gate ok"

echo "[contract-v1] step4: run session lock stress"
if ! (cd "${ROOT_DIR}" && LOOPS="${LOOPS}" bash scripts/m1_session_lock_stress.sh) >"${stress_log}" 2>&1; then
  echo "[contract-v1] FAIL: session stress failed, log=${stress_log}"
  tail -n 120 "${stress_log}" || true
  exit 6
fi
if ! grep -F -q "[m1-stress] done: pass=${LOOPS}/${LOOPS}" "${stress_log}"; then
  echo "[contract-v1] FAIL: stress done marker missing, expected pass=${LOOPS}/${LOOPS}"
  tail -n 120 "${stress_log}" || true
  exit 7
fi
echo "[contract-v1] PASS: session stress ok"

echo "[contract-v1] PASS: all checks passed"
echo "[contract-v1] logs:"
echo "  build=${build_log}"
echo "  demo=${demo_log}"
echo "  regression=${reg_log}"
echo "  stress=${stress_log}"
