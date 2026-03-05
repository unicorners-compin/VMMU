#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

DURATION_SEC="${DURATION_SEC:-1800}"
CHECK_INTERVAL_SEC="${CHECK_INTERVAL_SEC:-30}"
REPORT_DIR="${REPORT_DIR:-${ROOT_DIR}/docs/dev/reports}"
TS="$(date '+%Y-%m-%d_%H%M%S')"
LOG_PATH="/tmp/vmmu_dpdk_stability_${TS}.log"
REPORT_PATH="${REPORT_DIR}/${TS}-dpdk-30min-stability.md"
CMD_STR="STABILITY_DURATION_SEC=${DURATION_SEC} STABILITY_CHECK_INTERVAL_SEC=${CHECK_INTERVAL_SEC} POLICY_LOOPS=<auto> bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh"

mkdir -p "${REPORT_DIR}"

echo "[stability] start duration=${DURATION_SEC}s interval=${CHECK_INTERVAL_SEC}s"
START_TS="$(date '+%Y-%m-%d %H:%M:%S')"
POLICY_LOOPS_CALC=$(( (DURATION_SEC * 1000) / 100 + 200 ))
set +e
STABILITY_DURATION_SEC="${DURATION_SEC}" \
STABILITY_CHECK_INTERVAL_SEC="${CHECK_INTERVAL_SEC}" \
POLICY_LOOPS="${POLICY_LOOPS:-${POLICY_LOOPS_CALC}}" \
bash scripts/run_cloud_edge_vmmu_ros2_closed_loop.sh | tee "${LOG_PATH}"
RC=$?
set -e
END_TS="$(date '+%Y-%m-%d %H:%M:%S')"

{
  echo "# 纯DPDK稳定性测试报告"
  echo
  echo "- 开始时间: ${START_TS}"
  echo "- 结束时间: ${END_TS}"
  echo "- 时长秒: ${DURATION_SEC}"
  echo "- 检查间隔秒: ${CHECK_INTERVAL_SEC}"
  echo "- 执行命令: \\`${CMD_STR}\\`"
  echo "- 实际POLICY_LOOPS: ${POLICY_LOOPS:-${POLICY_LOOPS_CALC}}"
  echo "- 退出码: ${RC}"
  echo
  echo "## 结果"
  if [[ "${RC}" -eq 0 ]]; then
    echo "- PASS"
  else
    echo "- FAIL"
  fi
  echo
  echo "## 关键日志（末尾200行）"
  echo
  echo '```'
  tail -n 200 "${LOG_PATH}" || true
  echo '```'
} > "${REPORT_PATH}"

echo "[stability] report=${REPORT_PATH}"
exit "${RC}"
