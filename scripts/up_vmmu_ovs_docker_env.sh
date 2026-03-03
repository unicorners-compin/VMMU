#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

BR_NAME="${BR_NAME:-vmmu-br0}"
TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
TX_IP_CIDR="${TX_IP_CIDR:-10.77.0.10/24}"
RX_IP_CIDR="${RX_IP_CIDR:-10.77.0.11/24}"
IMAGE="${IMAGE:-docker-an-node5:latest}"
OVS_DOCKER_BIN="${OVS_DOCKER_BIN:-/usr/local/bin/ovs-docker}"

require_cmd() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "missing command: $1" >&2
    exit 1
  fi
}

require_cmd docker
require_cmd sudo
require_cmd ovs-vsctl
require_cmd "${OVS_DOCKER_BIN}"

cleanup_container() {
  local c="$1"
  if docker ps -a --format '{{.Names}}' | grep -qx "${c}"; then
    docker rm -f "${c}" >/dev/null
  fi
}

echo "[1/5] ensure fresh containers"
cleanup_container "${TX_CONTAINER}"
cleanup_container "${RX_CONTAINER}"

echo "[2/5] create containers (${IMAGE})"
docker run -d --name "${TX_CONTAINER}" --hostname "${TX_CONTAINER}" \
  --network none --privileged \
  -v /dev/hugepages:/dev/hugepages \
  -v "${ROOT_DIR}/flowcore_l2fwd_optimize_v3:/flowcore_l2fwd_optimize_v3" \
  "${IMAGE}" sleep infinity >/dev/null
docker run -d --name "${RX_CONTAINER}" --hostname "${RX_CONTAINER}" \
  --network none --privileged \
  -v /dev/hugepages:/dev/hugepages \
  -v "${ROOT_DIR}/flowcore_l2fwd_optimize_v3:/flowcore_l2fwd_optimize_v3" \
  "${IMAGE}" sleep infinity >/dev/null

echo "[3/5] ensure OVS bridge ${BR_NAME}"
if ! sudo ovs-vsctl br-exists "${BR_NAME}"; then
  sudo ovs-vsctl add-br "${BR_NAME}"
fi

echo "[4/5] attach containers to OVS"
sudo "${OVS_DOCKER_BIN}" add-port "${BR_NAME}" eth1 "${TX_CONTAINER}" --ipaddress="${TX_IP_CIDR}"
sudo "${OVS_DOCKER_BIN}" add-port "${BR_NAME}" eth1 "${RX_CONTAINER}" --ipaddress="${RX_IP_CIDR}"

echo "[5/5] verify connectivity"
TX_IP="${TX_IP_CIDR%/*}"
RX_IP="${RX_IP_CIDR%/*}"
docker exec "${TX_CONTAINER}" bash -lc "ping -c 2 ${RX_IP} >/dev/null"
docker exec "${RX_CONTAINER}" bash -lc "ping -c 2 ${TX_IP} >/dev/null"

echo "ready: tx=${TX_CONTAINER}(${TX_IP}) rx=${RX_CONTAINER}(${RX_IP}) bridge=${BR_NAME}"
