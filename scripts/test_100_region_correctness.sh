#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

CLOUD_CONTAINER="${CLOUD_CONTAINER:-vmmu-tx}"
EDGE_RUNTIME_CONTAINER="${EDGE_RUNTIME_CONTAINER:-vmmu-rx}"
EDGE_BRIDGE_CONTAINER="${EDGE_BRIDGE_CONTAINER:-vmmu-edge-bridge}"
BR_NAME="${BR_NAME:-vmmu-br0}"
EDGE_BRIDGE_IP_CIDR="${EDGE_BRIDGE_IP_CIDR:-10.77.0.12/24}"
EDGE_IP="${EDGE_IP:-10.77.0.11}"
UAVS="${UAVS:-100}"
MAP_PATH="${MAP_PATH:-/home/zyren/VMMU/tmp/cloud_edge_map_100.csv}"
REGISTRY_JSON="${REGISTRY_JSON:-/home/zyren/VMMU/tmp/uav_registry_100.json}"
REGISTRY_CSV="${REGISTRY_CSV:-/home/zyren/VMMU/tmp/uav_registry_100.csv}"
SESSION_ID="${SESSION_ID:-$(( ( ( $(date +%s) + RANDOM + RANDOM ) % 64535 ) + 1000 ))}"
DPDK_PORT="${DPDK_PORT:-0}"
DPDK_RXQ="${DPDK_RXQ:-0}"
DPDK_TXQ="${DPDK_TXQ:-0}"
RUNTIME_DPDK_EAL_ARGS="${RUNTIME_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=runtime100}"
CLOUD_DPDK_EAL_ARGS="${CLOUD_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=cloud100}"
BRIDGE_DPDK_EAL_ARGS="${BRIDGE_DPDK_EAL_ARGS:---vdev=net_af_packet1,iface=eth1 --no-pci --file-prefix=bridge100}"
BENCH_LCORE="${BENCH_LCORE:-1}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

cleanup() {
  "${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "pkill -x runtime-dpdk-se >/dev/null 2>&1 || true" || true
  "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "pkill -f '[v]mmu_runtime_bridge.py' >/dev/null 2>&1 || true; pkill -f '[s]warm_uav_manager_node' >/dev/null 2>&1 || true" || true
  sudo -n /usr/local/bin/ovs-docker del-port "${BR_NAME}" eth1 "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
  "${DOCKER_CMD[@]}" rm -f "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "[test100] up env"
bash scripts/cloud_edge_ros2_runtime_stack.sh up-env >/dev/null

echo "[test100] create bridge container"
"${DOCKER_CMD[@]}" rm -f "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
"${DOCKER_CMD[@]}" run -d --name "${EDGE_BRIDGE_CONTAINER}" --hostname "${EDGE_BRIDGE_CONTAINER}" \
  --network none --privileged \
  -v /dev/hugepages:/dev/hugepages \
  -v /home/zyren/VMMU/flowcore_l2fwd_optimize_v3:/flowcore_l2fwd_optimize_v3 \
  -v /opt/ros:/opt/ros:ro \
  -v /usr/lib/x86_64-linux-gnu/libpython3.10.so.1.0:/usr/lib/x86_64-linux-gnu/libpython3.10.so.1.0:ro \
  -v /usr/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:ro \
  -v /lib/x86_64-linux-gnu:/lib/x86_64-linux-gnu:ro \
  -v /usr/local/lib/x86_64-linux-gnu:/usr/local/lib/x86_64-linux-gnu:ro \
  -v /usr/lib/python3/dist-packages:/usr/lib/python3/dist-packages:ro \
  -v /etc/alternatives:/etc/alternatives:ro \
  -v /home/zyren/dynamic-UAV-topo:/home/zyren/dynamic-UAV-topo \
  -v /home/zyren/VMMU:/home/zyren/VMMU \
  docker-an-node5:latest sleep infinity >/dev/null
sudo -n /usr/local/bin/ovs-docker add-port "${BR_NAME}" eth1 "${EDGE_BRIDGE_CONTAINER}" --ipaddress="${EDGE_BRIDGE_IP_CIDR}" >/dev/null

EDGE_MAC="$("${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
CLOUD_MAC="$("${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
if [[ -z "${EDGE_MAC}" || -z "${CLOUD_MAC}" ]]; then
  echo "[test100] FAIL: cannot detect mac" >&2
  exit 11
fi

echo "[test100] compile binaries"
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
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/cloud_vmmu_batch_api.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client_dpdk.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_transport.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/cloud_vmmu_batch_api_host

echo "[test100] copy binaries"
"${DOCKER_CMD[@]}" cp /tmp/runtime_dpdk_server_host "${EDGE_RUNTIME_CONTAINER}:/tmp/runtime-dpdk-server"
"${DOCKER_CMD[@]}" cp /tmp/cloud_edge_region_bootstrap_host "${CLOUD_CONTAINER}:/tmp/cloud_edge_region_bootstrap"
"${DOCKER_CMD[@]}" cp /tmp/cloud_vmmu_batch_api_host "${CLOUD_CONTAINER}:/tmp/cloud_vmmu_batch_api"

echo "[test100] start runtime"
"${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "
  set -euo pipefail
  pkill -x runtime-dpdk-se >/dev/null 2>&1 || true
  nohup env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${CLOUD_MAC} VMMU_DPDK_EAL_ARGS='${RUNTIME_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/runtime-dpdk-server >/tmp/runtime_dpdk_server_100.log 2>&1 &
"
sleep 1

echo "[test100] bootstrap ${UAVS} uavs"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    CLOUD_EDGE_TRANSPORT=dpdk \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_edge_region_bootstrap ${EDGE_IP} 39090 ${UAVS} ${MAP_PATH} ${SESSION_ID}
" | tee /tmp/test100_bootstrap.log

grep -q "RESULT: OK" /tmp/test100_bootstrap.log

python3 scripts/build_uav_registry.py "${MAP_PATH}" "${REGISTRY_JSON}" "${REGISTRY_CSV}"
python3 scripts/validate_uav_registry.py "${REGISTRY_JSON}" "${UAVS}"

echo "[test100] isolation check (single process write-read-check)"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_vmmu_batch_api ${EDGE_IP} 39090 ${MAP_PATH} write-read-check 17 18 39.900001 116.400001 155 3.3 9001
" | tee /tmp/test100_check1718.log

grep -q "CHECK_PASS writer=17 observer=18" /tmp/test100_check1718.log

BENCH_ITER="${BENCH_ITER:-30}"
BENCH_ROUND_BASE="${BENCH_ROUND_BASE:-20000}"
echo "[test100] latency+rate benchmark all uavs iterations=${BENCH_ITER}"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_vmmu_batch_api ${EDGE_IP} 39090 ${MAP_PATH} bench-cmd-rw all ${BENCH_ITER} ${BENCH_ROUND_BASE}
" | tee /tmp/test100_bench.log

grep -q "BENCH_SUMMARY" /tmp/test100_bench.log

FAILCLOSE_ITER="${FAILCLOSE_ITER:-6}"
FAILCLOSE_ROUND_BASE="${FAILCLOSE_ROUND_BASE:-50000}"
FAILCLOSE_THRESHOLD="${FAILCLOSE_THRESHOLD:-3}"
FAILCLOSE_UAV_ID="${FAILCLOSE_UAV_ID:-17}"
FAILCLOSE_INJECT_FROM_ITER="${FAILCLOSE_INJECT_FROM_ITER:-1}"
FAILCLOSE_INJECT_UNTIL_ITER="${FAILCLOSE_INJECT_UNTIL_ITER:-3}"
FAILCLOSE_PROBE_INTERVAL="${FAILCLOSE_PROBE_INTERVAL:-1}"
FAILCLOSE_UNFREEZE_SUCCESSES="${FAILCLOSE_UNFREEZE_SUCCESSES:-1}"
echo "[test100] fail-close drill uav=${FAILCLOSE_UAV_ID} iter=${FAILCLOSE_ITER} threshold=${FAILCLOSE_THRESHOLD}"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    FAILCLOSE_INJECT_UAV_ID=${FAILCLOSE_UAV_ID} FAILCLOSE_INJECT_FROM_ITER=${FAILCLOSE_INJECT_FROM_ITER} \
    FAILCLOSE_INJECT_UNTIL_ITER=${FAILCLOSE_INJECT_UNTIL_ITER} \
    FAILCLOSE_PROBE_INTERVAL=${FAILCLOSE_PROBE_INTERVAL} FAILCLOSE_UNFREEZE_SUCCESSES=${FAILCLOSE_UNFREEZE_SUCCESSES} \
    /tmp/cloud_vmmu_batch_api ${EDGE_IP} 39090 ${MAP_PATH} bench-cmd-rw-failclose all ${FAILCLOSE_ITER} ${FAILCLOSE_ROUND_BASE} ${FAILCLOSE_THRESHOLD}
" | tee /tmp/test100_failclose.log

grep -q "FAILCLOSE_EVENT freeze uav=${FAILCLOSE_UAV_ID}" /tmp/test100_failclose.log
grep -q "FAILCLOSE_EVENT unfreeze uav=${FAILCLOSE_UAV_ID}" /tmp/test100_failclose.log
grep -q "FAILCLOSE_SUMMARY" /tmp/test100_failclose.log

echo "[test100] PASS"
