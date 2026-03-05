#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

CLOUD_CONTAINER="${CLOUD_CONTAINER:-vmmu-tx}"
EDGE_RUNTIME_CONTAINER="${EDGE_RUNTIME_CONTAINER:-vmmu-rx}"
BR_NAME="${BR_NAME:-vmmu-br0}"
EDGE_IP="${EDGE_IP:-10.77.0.11}"
UAVS="${UAVS:-20}"
MAP_PATH="${MAP_PATH:-/home/zyren/VMMU/tmp/cloud_edge_map_policy.csv}"
SESSION_ID="${SESSION_ID:-$(( ( ( $(date +%s) + RANDOM + RANDOM ) % 64535 ) + 1000 ))}"
DPDK_PORT="${DPDK_PORT:-0}"
DPDK_RXQ="${DPDK_RXQ:-0}"
DPDK_TXQ="${DPDK_TXQ:-0}"
RUNTIME_DPDK_EAL_ARGS="${RUNTIME_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=runtime_policy}"
CLOUD_DPDK_EAL_ARGS="${CLOUD_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=cloud_policy}"
BENCH_LCORE="${BENCH_LCORE:-1}"

LOOPS="${LOOPS:-8}"
INTERVAL_MS="${INTERVAL_MS:-10}"
FAIL_THRESHOLD="${FAIL_THRESHOLD:-2}"
PROBE_INTERVAL="${PROBE_INTERVAL:-1}"
UNFREEZE_SUCCESSES="${UNFREEZE_SUCCESSES:-1}"
INJECT_UAV_ID="${INJECT_UAV_ID:-7}"
INJECT_FROM_ROUND="${INJECT_FROM_ROUND:-1}"
INJECT_UNTIL_ROUND="${INJECT_UNTIL_ROUND:-3}"
METRICS_PATH_IN_CONTAINER="${METRICS_PATH_IN_CONTAINER:-/tmp/policy_failclose_metrics.csv}"
EVENTS_PATH_IN_CONTAINER="${EVENTS_PATH_IN_CONTAINER:-/tmp/policy_failclose_events.jsonl}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

cleanup() {
  "${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "pkill -x runtime-dpdk-se >/dev/null 2>&1 || true" || true
}
trap cleanup EXIT

echo "[policy-failclose] up env"
bash scripts/cloud_edge_ros2_runtime_stack.sh up-env >/dev/null

EDGE_MAC="$("${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
CLOUD_MAC="$("${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
if [[ -z "${EDGE_MAC}" || -z "${CLOUD_MAC}" ]]; then
  echo "[policy-failclose] FAIL: cannot detect mac" >&2
  exit 11
fi

echo "[policy-failclose] compile binaries"
gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_server.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/runtime_dpdk_server_host

gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/cloud_edge_region_bootstrap.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client_dpdk.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_transport.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/cloud_edge_region_bootstrap_host

gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/cloud_vmmu_policy_daemon.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client_dpdk.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_transport.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/cloud_vmmu_policy_daemon_host

echo "[policy-failclose] copy binaries"
"${DOCKER_CMD[@]}" cp /tmp/runtime_dpdk_server_host "${EDGE_RUNTIME_CONTAINER}:/tmp/runtime-dpdk-server"
"${DOCKER_CMD[@]}" cp /tmp/cloud_edge_region_bootstrap_host "${CLOUD_CONTAINER}:/tmp/cloud_edge_region_bootstrap"
"${DOCKER_CMD[@]}" cp /tmp/cloud_vmmu_policy_daemon_host "${CLOUD_CONTAINER}:/tmp/cloud_vmmu_policy_daemon"

echo "[policy-failclose] start runtime"
"${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "
  set -euo pipefail
  pkill -x runtime-dpdk-se >/dev/null 2>&1 || true
  nohup env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${CLOUD_MAC} VMMU_DPDK_EAL_ARGS='${RUNTIME_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/runtime-dpdk-server >/tmp/runtime_dpdk_server_policy.log 2>&1 &
"
sleep 1

echo "[policy-failclose] bootstrap ${UAVS} uavs"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    CLOUD_EDGE_TRANSPORT=dpdk \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_edge_region_bootstrap ${EDGE_IP} 39090 ${UAVS} ${MAP_PATH} ${SESSION_ID}
" | tee /tmp/policy_failclose_bootstrap.log
grep -q "RESULT: OK" /tmp/policy_failclose_bootstrap.log

echo "[policy-failclose] run policy daemon with fail-close injection"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    CLOUD_EDGE_TRANSPORT=dpdk \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    POLICY_FAILCLOSE_THRESHOLD=${FAIL_THRESHOLD} POLICY_FAILCLOSE_PROBE_INTERVAL=${PROBE_INTERVAL} \
    POLICY_FAILCLOSE_UNFREEZE_SUCCESSES=${UNFREEZE_SUCCESSES} \
    POLICY_FAILCLOSE_INJECT_UAV_ID=${INJECT_UAV_ID} POLICY_FAILCLOSE_INJECT_FROM_ROUND=${INJECT_FROM_ROUND} \
    POLICY_FAILCLOSE_INJECT_UNTIL_ROUND=${INJECT_UNTIL_ROUND} \
    POLICY_METRICS_PATH=${METRICS_PATH_IN_CONTAINER} \
    POLICY_EVENTS_PATH=${EVENTS_PATH_IN_CONTAINER} \
    /tmp/cloud_vmmu_policy_daemon ${EDGE_IP} 39090 ${MAP_PATH} ${LOOPS} ${INTERVAL_MS}
" | tee /tmp/policy_failclose_daemon.log

grep -q "FAILCLOSE_EVENT freeze uav=${INJECT_UAV_ID}" /tmp/policy_failclose_daemon.log
grep -q "FAILCLOSE_EVENT unfreeze uav=${INJECT_UAV_ID}" /tmp/policy_failclose_daemon.log
grep -q "RESULT: OK" /tmp/policy_failclose_daemon.log

"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "cat ${METRICS_PATH_IN_CONTAINER}" > /tmp/policy_failclose_metrics.csv
grep -q "^phase,round,ok_writes,read_err,write_err,frozen_uav,frozen_skip,freeze_events,unfreeze_events,probe_attempts,probe_ok$" /tmp/policy_failclose_metrics.csv
grep -q "^summary," /tmp/policy_failclose_metrics.csv

"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "cat ${EVENTS_PATH_IN_CONTAINER}" > /tmp/policy_failclose_events.jsonl
grep -q '"type":"failclose_freeze"' /tmp/policy_failclose_events.jsonl
grep -q '"type":"failclose_unfreeze"' /tmp/policy_failclose_events.jsonl
grep -q '"type":"summary"' /tmp/policy_failclose_events.jsonl

echo "[policy-failclose] PASS"
