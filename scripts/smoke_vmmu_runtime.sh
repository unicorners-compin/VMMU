#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
RX_IP="${RX_IP:-10.77.0.11}"
DURATION="${DURATION:-8}"
ACK_WINDOWS="${ACK_WINDOWS:-16}"
REPORT_DIR="${REPORT_DIR:-/tmp/vmmu_runtime_smoke}"

DOCKER=docker \
TX_CONTAINER="${TX_CONTAINER}" \
RX_CONTAINER="${RX_CONTAINER}" \
RX_IP="${RX_IP}" \
DURATION="${DURATION}" \
ACK_WINDOWS="${ACK_WINDOWS}" \
REPORT_DIR="${REPORT_DIR}" \
bash scripts/runtime_stability_10min.sh
