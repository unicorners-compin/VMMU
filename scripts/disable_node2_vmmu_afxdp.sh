#!/usr/bin/env bash
set -euo pipefail

NODE2="${NODE2:-vmmu-net-ebpf2}"
BIN="${BIN:-/tmp/vmmu_node2_afxdp_user}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

"${DOCKER_CMD[@]}" inspect "${NODE2}" >/dev/null
"${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "
  pkill -f '${BIN}' || true
  ip link set dev eth1 xdp off >/dev/null 2>&1 || true
  ip link set dev eth2 xdp off >/dev/null 2>&1 || true
  rm -f /tmp/node2_afxdp_eth1.log /tmp/node2_afxdp_eth2.log
"

echo "PASS: node2 afxdp disabled"
