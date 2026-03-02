#!/usr/bin/env bash
set -euo pipefail

BR_NAME="${BR_NAME:-vmmu-br0}"
TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
OVS_DOCKER_BIN="${OVS_DOCKER_BIN:-/usr/local/bin/ovs-docker}"

if command -v sudo >/dev/null 2>&1 && command -v "${OVS_DOCKER_BIN}" >/dev/null 2>&1; then
  sudo "${OVS_DOCKER_BIN}" del-port "${BR_NAME}" eth1 "${TX_CONTAINER}" >/dev/null 2>&1 || true
  sudo "${OVS_DOCKER_BIN}" del-port "${BR_NAME}" eth1 "${RX_CONTAINER}" >/dev/null 2>&1 || true
fi

docker rm -f "${TX_CONTAINER}" "${RX_CONTAINER}" >/dev/null 2>&1 || true

if sudo ovs-vsctl br-exists "${BR_NAME}"; then
  sudo ovs-vsctl del-br "${BR_NAME}"
fi

echo "cleaned: containers(${TX_CONTAINER},${RX_CONTAINER}) bridge(${BR_NAME})"
