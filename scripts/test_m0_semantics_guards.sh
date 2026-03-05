#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOW_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"
LOG_DIR="${LOG_DIR:-/tmp/vmmu_m0_semantics_$(date +%Y%m%d_%H%M%S)}"
mkdir -p "${LOG_DIR}"

TEST_LOG="${LOG_DIR}/vmmu_ros2_semantics_test.log"

echo "[m0] build vmmu-ros2-semantics-test"
make -C "${FLOW_DIR}" vmmu-ros2-semantics-test -j4 >/tmp/vmmu_m0_build.log 2>&1

echo "[m0] run semantics test"
"${FLOW_DIR}/vmmu-ros2-semantics-test" | tee "${TEST_LOG}"

grep -q '^PASS: stale_state_guard_same_round$' "${TEST_LOG}"
grep -q '^PASS: stale_state_guard_older_round$' "${TEST_LOG}"
grep -q '^PASS: newer_round_refresh$' "${TEST_LOG}"
grep -q '^PASS: m0_semantics_test$' "${TEST_LOG}"

echo "[m0] PASS"
echo "[m0] log=${TEST_LOG}"
