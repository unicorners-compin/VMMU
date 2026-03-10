#!/usr/bin/env bash
set -euo pipefail

NET1="${NET1:-vmmu-net-ebpf1}"
NET2="${NET2:-vmmu-net-ebpf2}"
NET3="${NET3:-vmmu-net-ebpf3}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

check_node() {
  local n="$1"
  echo "=== ${n} ==="
  "${DOCKER_CMD[@]}" inspect "${n}" >/dev/null
  "${DOCKER_CMD[@]}" exec "${n}" bash -lc '
    set -e
    tc filter show dev eth1 ingress | grep -q "bpf"
    tc filter show dev eth2 ingress | grep -q "bpf"
    tc filter show dev eth1 egress  | grep -q "bpf"
    tc filter show dev eth2 egress  | grep -q "bpf"
    ip -details link show dev eth1 | grep -qi "xdp"
    ip -details link show dev eth2 | grep -qi "xdp"
    echo "[ok] tc/xdp attached on eth1+eth2"
  '
}

check_node "${NET1}"
check_node "${NET2}"
check_node "${NET3}"

echo "PASS: all net nodes have tc-bpf + xdp attached"
