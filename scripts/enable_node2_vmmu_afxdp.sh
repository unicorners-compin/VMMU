#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
NODE2="${NODE2:-vmmu-net-ebpf2}"
OBJ="${OBJ:-/tmp/vmmu_node2_xdp_kern.bpf.o}"
BIN="${BIN:-/tmp/vmmu_node2_afxdp_user}"
ETHERTYPE="${VMMU_ETHERTYPE:-0x88B5}"
PORT_A="${VMMU_UDP_PORT_A:-9000}"
PORT_B="${VMMU_UDP_PORT_B:-9001}"
SPPV2_WIDTH_CHUNKS="${SPPV2_WIDTH_CHUNKS:-64}"
SPPV2_ENABLE="${SPPV2_ENABLE:-1}"
SPPV2_MODE="${SPPV2_MODE:-2}"
FORWARD_ENABLE="${FORWARD_ENABLE:-0}"
FORWARD_IP="${FORWARD_IP:-10.88.34.2}"
FORWARD_PORT="${FORWARD_PORT:-9100}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

compile_local() {
  clang -O2 -g -target bpf -D__TARGET_ARCH_x86 \
    -c "${ROOT_DIR}/scripts/ebpf/vmmu_node2_xdp_kern.c" \
    -o "${OBJ}"
  gcc -O2 -g \
    "${ROOT_DIR}/scripts/ebpf/vmmu_node2_afxdp_user.c" \
    -o "${BIN}" -lbpf -lelf -lz
}

deploy_and_run() {
  "${DOCKER_CMD[@]}" inspect "${NODE2}" >/dev/null
  "${DOCKER_CMD[@]}" cp "${OBJ}" "${NODE2}:${OBJ}"
  "${DOCKER_CMD[@]}" cp "${BIN}" "${NODE2}:${BIN}"
  "${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "chmod +x '${BIN}'"

  "${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "
    pids=\$(ps -eo pid,args | awk '\$2==\"${BIN}\"{print \$1}');
    [ -z \"\$pids\" ] || kill \$pids || true
  "
  "${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "ip link set dev eth1 xdp off >/dev/null 2>&1 || true; ip link set dev eth2 xdp off >/dev/null 2>&1 || true"

  "${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc \
    "nohup '${BIN}' --ifname eth1 --queue 0 --obj '${OBJ}' --ether-type '${ETHERTYPE}' --udp-port-a '${PORT_A}' --udp-port-b '${PORT_B}' --forward-enable '${FORWARD_ENABLE}' --forward-ip '${FORWARD_IP}' --forward-port '${FORWARD_PORT}' --sppv2-enable '${SPPV2_ENABLE}' --sppv2-mode '${SPPV2_MODE}' --sppv2-width-chunks '${SPPV2_WIDTH_CHUNKS}' >/tmp/node2_afxdp_eth1.log 2>&1 &"
  "${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc \
    "nohup '${BIN}' --ifname eth2 --queue 0 --obj '${OBJ}' --ether-type '${ETHERTYPE}' --udp-port-a '${PORT_A}' --udp-port-b '${PORT_B}' --forward-enable '${FORWARD_ENABLE}' --forward-ip '${FORWARD_IP}' --forward-port '${FORWARD_PORT}' --sppv2-enable '${SPPV2_ENABLE}' --sppv2-mode '${SPPV2_MODE}' --sppv2-width-chunks '${SPPV2_WIDTH_CHUNKS}' >/tmp/node2_afxdp_eth2.log 2>&1 &"
}

echo "[1/3] compile bpf + afxdp user app"
compile_local
echo "[2/3] deploy to ${NODE2}"
deploy_and_run
echo "[3/3] done"
echo "PASS: node2 afxdp enabled (eth1+eth2), forward=${FORWARD_ENABLE} ${FORWARD_IP}:${FORWARD_PORT}, sppv2_enable=${SPPV2_ENABLE}, sppv2_mode=${SPPV2_MODE}, logs: /tmp/node2_afxdp_eth{1,2}.log"
