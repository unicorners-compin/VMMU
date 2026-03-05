#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

DURATION_SEC="${DURATION_SEC:-120}"
CHECK_INTERVAL_SEC="${CHECK_INTERVAL_SEC:-20}"
REPORT_DIR="${REPORT_DIR:-/tmp/vmmu_runtime_smoke}"

DURATION_SEC="${DURATION_SEC}" \
CHECK_INTERVAL_SEC="${CHECK_INTERVAL_SEC}" \
REPORT_DIR="${REPORT_DIR}" \
bash scripts/runtime_stability_30min_dpdk.sh
