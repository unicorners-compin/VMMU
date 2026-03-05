#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
FLOW_DIR="${ROOT_DIR}/flowcore_l2fwd_optimize_v3"

BR_NAME="${BR_NAME:-vmmu-br0}"
CLOUD_CONTAINER="${CLOUD_CONTAINER:-vmmu-tx}"
EDGE_A_CONTAINER="${EDGE_A_CONTAINER:-vmmu-rx}"
EDGE_B_CONTAINER="${EDGE_B_CONTAINER:-vmmu-rx2}"
EDGE_B_IP_CIDR="${EDGE_B_IP_CIDR:-10.77.0.12/24}"
EDGE_A_IP="${EDGE_A_IP:-10.77.0.11}"
EDGE_B_IP="${EDGE_B_IP:-10.77.0.12}"
IMAGE="${IMAGE:-docker-an-node5:latest}"
OVS_DOCKER_BIN="${OVS_DOCKER_BIN:-/usr/local/bin/ovs-docker}"

LOG_DIR="${LOG_DIR:-/tmp/vmmu_multi_edge_handover}"
mkdir -p "${LOG_DIR}"
TS="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/multi_edge_handover_${TS}.log"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

ensure_edge_b() {
  if ! "${DOCKER_CMD[@]}" inspect "${EDGE_B_CONTAINER}" >/dev/null 2>&1; then
    echo "[handover] create ${EDGE_B_CONTAINER}"
    "${DOCKER_CMD[@]}" run -d --name "${EDGE_B_CONTAINER}" --hostname "${EDGE_B_CONTAINER}" \
      --network none --privileged \
      -v /dev/hugepages:/dev/hugepages \
      -v "${FLOW_DIR}:/flowcore_l2fwd_optimize_v3" \
      "${IMAGE}" sleep infinity >/dev/null
  fi
  sudo -n "${OVS_DOCKER_BIN}" del-port "${BR_NAME}" eth1 "${EDGE_B_CONTAINER}" >/dev/null 2>&1 || true
  sudo -n "${OVS_DOCKER_BIN}" add-port "${BR_NAME}" eth1 "${EDGE_B_CONTAINER}" --ipaddress="${EDGE_B_IP_CIDR}" >/dev/null
}

start_runtime_on_edge() {
  local edge="$1"
  local cloud_mac="$2"
  local tag="$3"
  "${DOCKER_CMD[@]}" exec "${edge}" bash -lc "pkill -f '[r]untime-dpdk-server' || true"
  "${DOCKER_CMD[@]}" exec "${edge}" bash -lc "nohup env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    FC_RUNTIME_HEAP_BYTES=268435456 \
    VMMU_DPDK_PORT=0 VMMU_DPDK_RXQ=0 VMMU_DPDK_TXQ=0 \
    VMMU_DPDK_DST_MAC='${cloud_mac}' \
    VMMU_DPDK_EAL_ARGS='--vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=runtime-${tag}' \
    /flowcore_l2fwd_optimize_v3/runtime-dpdk-server >/tmp/runtime_dpdk_${tag}.log 2>&1 &"
}

run_case_to_edge() {
  local edge_name="$1"
  local edge_mac="$2"
  local sid="$3"
  local out_log="$4"
  "${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "cd /flowcore_l2fwd_optimize_v3 && \
    env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_SESSION_ID='${sid}' VMMU_ACK_WINDOW=64 VMMU_TIMEOUT_MS=1500 \
    VMMU_DPDK_PORT=0 VMMU_DPDK_RXQ=0 VMMU_DPDK_TXQ=0 \
    VMMU_DPDK_DST_MAC='${edge_mac}' \
    VMMU_DPDK_EAL_ARGS='--vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=cloud-${edge_name}-${sid}' \
    ./vmmu-api-demo 4096 dpdk" | tee "${out_log}"
  grep -q 'PASS: bytes=4096' "${out_log}"
}

{
  echo "[handover] build binaries"
  make -C "${FLOW_DIR}" runtime-dpdk-server vmmu-api-demo -j4 >/tmp/multi_edge_handover_build_${TS}.log 2>&1

  echo "[handover] ensure containers"
  "${DOCKER_CMD[@]}" inspect "${CLOUD_CONTAINER}" >/dev/null
  "${DOCKER_CMD[@]}" inspect "${EDGE_A_CONTAINER}" >/dev/null
  ensure_edge_b

  echo "[handover] sync binaries"
  "${DOCKER_CMD[@]}" cp "${FLOW_DIR}/runtime-dpdk-server" "${EDGE_A_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime-dpdk-server"
  "${DOCKER_CMD[@]}" cp "${FLOW_DIR}/runtime-dpdk-server" "${EDGE_B_CONTAINER}:/flowcore_l2fwd_optimize_v3/runtime-dpdk-server"
  "${DOCKER_CMD[@]}" cp "${FLOW_DIR}/vmmu-api-demo" "${CLOUD_CONTAINER}:/flowcore_l2fwd_optimize_v3/vmmu-api-demo"

  echo "[handover] verify connectivity"
  "${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "ping -c 1 -W 1 ${EDGE_A_IP} >/dev/null"
  "${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "ping -c 1 -W 1 ${EDGE_B_IP} >/dev/null"

  cloud_mac="$("${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" cat /sys/class/net/eth1/address | tr -d '[:space:]')"
  edge_a_mac="$("${DOCKER_CMD[@]}" exec "${EDGE_A_CONTAINER}" cat /sys/class/net/eth1/address | tr -d '[:space:]')"
  edge_b_mac="$("${DOCKER_CMD[@]}" exec "${EDGE_B_CONTAINER}" cat /sys/class/net/eth1/address | tr -d '[:space:]')"
  echo "METRIC cloud_mac=${cloud_mac}"
  echo "METRIC edge_a_mac=${edge_a_mac}"
  echo "METRIC edge_b_mac=${edge_b_mac}"

  echo "[handover] start runtime on edge-a and edge-b"
  start_runtime_on_edge "${EDGE_A_CONTAINER}" "${cloud_mac}" "edgea"
  start_runtime_on_edge "${EDGE_B_CONTAINER}" "${cloud_mac}" "edgeb"
  sleep 2

  echo "[handover] run cloud->edge-a"
  run_case_to_edge "edgea" "${edge_a_mac}" 7001 "${LOG_DIR}/case_edgea_1_${TS}.log"
  echo "[handover] run cloud->edge-b"
  run_case_to_edge "edgeb" "${edge_b_mac}" 7002 "${LOG_DIR}/case_edgeb_1_${TS}.log"
  echo "[handover] run cloud->edge-a (handover back)"
  run_case_to_edge "edgea" "${edge_a_mac}" 7003 "${LOG_DIR}/case_edgea_2_${TS}.log"

  echo "METRIC handover_steps=3"
  echo "PASS: multi_edge_handover_smoke"
} | tee "${LOG_FILE}"

echo "[handover] log=${LOG_FILE}"
