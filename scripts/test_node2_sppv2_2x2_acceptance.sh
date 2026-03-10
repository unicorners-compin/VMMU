#!/usr/bin/env bash
set -euo pipefail

EDGE1="${EDGE1:-vmmu-edge-dpdk1}"
NODE2="${NODE2:-vmmu-net-ebpf2}"
DST_IP="${DST_IP:-10.88.34.2}"
DST_PORT="${DST_PORT:-9000}"
LOG_PATH="${LOG_PATH:-/tmp/node2_afxdp_eth1.log}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

extract_counter() {
  local line
  line="$(${DOCKER_CMD[@]} exec "${NODE2}" bash -lc "grep -o 'sppv2_2x2=[0-9]\\+' '${LOG_PATH}' | tail -n 1" || true)"
  if [[ -z "${line}" ]]; then
    echo "0"
    return
  fi
  echo "${line#*=}"
}

echo "[1/3] read baseline counter"
before="$(extract_counter)"
echo "baseline sppv2_2x2=${before}"

echo "[2/3] send synthetic vmmu chunks for 2x2 acceptance"
SESSION_ID="$(( (RANDOM << 16) | RANDOM ))"
REGION_ID="$(( (RANDOM << 16) | RANDOM ))"
${DOCKER_CMD[@]} exec -i "${EDGE1}" python3 - <<PY
import socket, struct

dst = ('${DST_IP}', int('${DST_PORT}'))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
fmt = '<IBBHII16sQIIIHHHHHH'
MAGIC = 0x46524354
VERSION = 1
OP = 2
SESSION = int('${SESSION_ID}') & 0xFFFF
REGION = int('${REGION_ID}') & 0xFFFFFFFF
GEN = 7
TOTAL = 256
chunks = [0, 1, 64, 65, 2, 66]
for req, c in enumerate(chunks, 1):
    hdr = struct.pack(fmt, MAGIC, VERSION, OP, 0, req, 0, b'\x00' * 16,
                      0, 0, 16, REGION, GEN, c, TOTAL, 1, 0, SESSION)
    s.sendto(hdr + bytes([c & 0xff]), dst)
print('sent', len(chunks))
PY
sleep 2

echo "[3/3] check counter growth"
after="$(extract_counter)"
echo "after sppv2_2x2=${after}"
if [[ "${after}" -le "${before}" ]]; then
  echo "FAIL: sppv2_2x2 did not increase"
  exit 1
fi

echo "PASS: sppv2 2x2 acceptance passed (delta=$((after-before)))"
