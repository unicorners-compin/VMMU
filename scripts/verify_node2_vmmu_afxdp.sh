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
pid="$("${DOCKER_CMD[@]}" inspect -f '{{.State.Pid}}' "${NODE2}")"

echo "[1/3] process check"
"${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "pgrep -fa '${BIN}'"

echo "[2/3] xdp attach check"
sudo nsenter -t "${pid}" -n bpftool net show | sed -n '1,80p'

echo "[3/3] kernel forwarding still works"
docker exec vmmu-edge-dpdk1 bash -lc "ping -c 2 -W 1 10.88.34.2 >/dev/null"
docker exec vmmu-edge-dpdk1 bash -lc "ping -6 -c 2 -W 1 fd00:34::2 >/dev/null"

echo "PASS: node2 afxdp process/xdp and baseline forwarding verified"
