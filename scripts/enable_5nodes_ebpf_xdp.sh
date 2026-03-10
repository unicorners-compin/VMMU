#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${ROOT_DIR}/scripts/ebpf/vmmu_node_datapath_kern.c"
OBJ="${OBJ:-/tmp/vmmu_node_datapath.bpf.o}"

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

for cmd in clang docker; do
  command -v "${cmd}" >/dev/null 2>&1 || { echo "missing command: ${cmd}" >&2; exit 1; }
done

clang -O2 -g -target bpf -D__TARGET_ARCH_x86 -c "${SRC}" -o "${OBJ}"

attach_node() {
  local n="$1"
  "${DOCKER_CMD[@]}" inspect "${n}" >/dev/null
  "${DOCKER_CMD[@]}" cp "${OBJ}" "${n}:/tmp/vmmu_node_datapath.bpf.o"
  "${DOCKER_CMD[@]}" exec "${n}" bash -lc '
    set -e
    tc qdisc replace dev eth1 clsact
    tc qdisc replace dev eth2 clsact
    tc filter replace dev eth1 ingress prio 10 handle 1 bpf da obj /tmp/vmmu_node_datapath.bpf.o sec tc_ingress
    tc filter replace dev eth2 ingress prio 10 handle 1 bpf da obj /tmp/vmmu_node_datapath.bpf.o sec tc_ingress
    tc filter replace dev eth1 egress  prio 10 handle 1 bpf da obj /tmp/vmmu_node_datapath.bpf.o sec tc_egress
    tc filter replace dev eth2 egress  prio 10 handle 1 bpf da obj /tmp/vmmu_node_datapath.bpf.o sec tc_egress
    ip link set dev eth1 xdp off >/dev/null 2>&1 || true
    ip link set dev eth2 xdp off >/dev/null 2>&1 || true
    ip link set dev eth1 xdpgeneric obj /tmp/vmmu_node_datapath.bpf.o sec xdp
    ip link set dev eth2 xdpgeneric obj /tmp/vmmu_node_datapath.bpf.o sec xdp
  '
}

echo "[1/2] compile ebpf object: ${OBJ}"
echo "[2/2] attach tc-bpf + xdp to ${NET1}, ${NET2}, ${NET3}"
attach_node "${NET1}"
attach_node "${NET2}"
attach_node "${NET3}"

echo "PASS: enabled tc-bpf + xdp on 3 net nodes"
