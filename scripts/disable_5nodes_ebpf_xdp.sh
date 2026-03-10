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

detach_node() {
  local n="$1"
  "${DOCKER_CMD[@]}" inspect "${n}" >/dev/null
  "${DOCKER_CMD[@]}" exec "${n}" bash -lc '
    ip link set dev eth1 xdp off >/dev/null 2>&1 || true
    ip link set dev eth2 xdp off >/dev/null 2>&1 || true
    tc filter del dev eth1 ingress prio 10 >/dev/null 2>&1 || true
    tc filter del dev eth2 ingress prio 10 >/dev/null 2>&1 || true
    tc filter del dev eth1 egress  prio 10 >/dev/null 2>&1 || true
    tc filter del dev eth2 egress  prio 10 >/dev/null 2>&1 || true
    tc qdisc del dev eth1 clsact >/dev/null 2>&1 || true
    tc qdisc del dev eth2 clsact >/dev/null 2>&1 || true
    rm -f /tmp/vmmu_node_datapath.bpf.o
  '
}

detach_node "${NET1}"
detach_node "${NET2}"
detach_node "${NET3}"

echo "PASS: detached tc-bpf + xdp from 3 net nodes"
