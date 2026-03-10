#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
EDGE1="${EDGE1:-vmmu-edge-dpdk1}"
EDGE2="${EDGE2:-vmmu-edge-dpdk2}"
RECV_NODE="${RECV_NODE:-vmmu-net-ebpf3}"
NODE2="${NODE2:-vmmu-net-ebpf2}"
DST_IP="${DST_IP:-10.88.34.2}"
DST_PORT="${DST_PORT:-9000}"
RECV_PORT="${RECV_PORT:-9100}"
FORWARD_IP="${FORWARD_IP:-10.88.23.2}"
OUT_DIR="${OUT_DIR:-/tmp/sppv2_image_e2e}"

IMG_W="${IMG_W:-128}"
IMG_H="${IMG_H:-128}"
TILE_SIZE="${TILE_SIZE:-32}"
GENERATION="${GENERATION:-9}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

WIDTH_CHUNKS=$((IMG_W / TILE_SIZE))
HEIGHT_CHUNKS=$((IMG_H / TILE_SIZE))
TOTAL_CHUNKS=$((WIDTH_CHUNKS * HEIGHT_CHUNKS))
SESSION_ID="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
REGION_ID="$(( (RANDOM << 16) | RANDOM ))"

mkdir -p "${OUT_DIR}"
TMP_RECV_PY="/tmp/sppv2_recv_${SESSION_ID}.py"
TMP_SEND_PY="/tmp/sppv2_send_${SESSION_ID}.py"

cat >"${TMP_RECV_PY}" <<'PY'
#!/usr/bin/env python3
import json
import socket
import struct
import sys
import time

session_id = int(sys.argv[1]) & 0xFFFF
region_id = int(sys.argv[2]) & 0xFFFFFFFF
generation = int(sys.argv[3]) & 0xFFFF
width_chunks = int(sys.argv[4])
height_chunks = int(sys.argv[5])
tile_size = int(sys.argv[6])
recv_port = int(sys.argv[7])
timeout_s = int(sys.argv[8])
pgm_path = sys.argv[9]
meta_path = sys.argv[10]

fmt = '<IBBHII16sQIIIHHHHHH'
hdr_len = struct.calcsize(fmt)
img_w = width_chunks * tile_size
img_h = height_chunks * tile_size
total = width_chunks * height_chunks
tile_bytes = tile_size * tile_size

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(('0.0.0.0', recv_port))
s.settimeout(0.5)

chunks = {}
start = time.time()
while time.time() - start < timeout_s and len(chunks) < total:
    try:
        data, _ = s.recvfrom(4096)
    except socket.timeout:
        continue
    if len(data) < hdr_len + tile_bytes:
        continue
    h = struct.unpack(fmt, data[:hdr_len])
    magic, version, op, _flags, _req, _st, _ip, _va, _off, _sz, rid, gen, cid, tcnt, dlen, _aw, sid = h
    if magic != 0x46524354 or version != 1:
        continue
    if sid != session_id or rid != region_id or gen != generation:
        continue
    if tcnt != total or cid >= total:
        continue
    payload = data[hdr_len:hdr_len + tile_bytes]
    if len(payload) != tile_bytes:
        continue
    chunks[cid] = payload

img = bytearray(img_w * img_h)
for cid, payload in chunks.items():
    r = cid // width_chunks
    c = cid % width_chunks
    base_y = r * tile_size
    base_x = c * tile_size
    for ty in range(tile_size):
        src_off = ty * tile_size
        dst_off = (base_y + ty) * img_w + base_x
        img[dst_off:dst_off + tile_size] = payload[src_off:src_off + tile_size]

with open(pgm_path, 'wb') as f:
    f.write(f"P5\n{img_w} {img_h}\n255\n".encode('ascii'))
    f.write(img)
with open(meta_path, 'w', encoding='utf-8') as f:
    json.dump({
        "received_chunks": len(chunks),
        "expected_chunks": total,
        "session_id": session_id,
        "region_id": region_id,
        "generation": generation
    }, f)
PY

cat >"${TMP_SEND_PY}" <<'PY'
#!/usr/bin/env python3
import socket
import struct
import sys
import time

dst_ip = sys.argv[1]
dst_port = int(sys.argv[2])
img_w = int(sys.argv[3])
img_h = int(sys.argv[4])
tile_size = int(sys.argv[5])
session_id = int(sys.argv[6]) & 0xFFFF
region_id = int(sys.argv[7]) & 0xFFFFFFFF
generation = int(sys.argv[8]) & 0xFFFF
in_pgm = sys.argv[9]
exp_pgm = sys.argv[10]

fmt = '<IBBHII16sQIIIHHHHHH'
magic = 0x46524354
version = 1
op = 2
flags = 0
status = 0
peer_ip = b'\x00' * 16
vaddr = 0
offset = 0
ack_window = 0

img = bytearray(img_w * img_h)
for y in range(img_h):
    row_off = y * img_w
    for x in range(img_w):
        img[row_off + x] = (x * 3 + y * 5) & 0xFF
expected = bytes((255 - v) & 0xFF for v in img)

with open(in_pgm, 'wb') as f:
    f.write(f"P5\n{img_w} {img_h}\n255\n".encode('ascii'))
    f.write(img)
with open(exp_pgm, 'wb') as f:
    f.write(f"P5\n{img_w} {img_h}\n255\n".encode('ascii'))
    f.write(expected)

width_chunks = img_w // tile_size
height_chunks = img_h // tile_size
total_chunks = width_chunks * height_chunks
tile_bytes = tile_size * tile_size
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
req_id = 1
for r in range(height_chunks):
    for c in range(width_chunks):
        cid = r * width_chunks + c
        tile_buf = bytearray(tile_bytes)
        for ty in range(tile_size):
            src_off = (r * tile_size + ty) * img_w + (c * tile_size)
            dst_off = ty * tile_size
            tile_buf[dst_off:dst_off + tile_size] = img[src_off:src_off + tile_size]
        payload = bytes(tile_buf)
        hdr = struct.pack(fmt, magic, version, op, flags, req_id, status, peer_ip,
                          vaddr, offset, tile_bytes, region_id, generation, cid,
                          total_chunks, tile_bytes, ack_window, session_id)
        s.sendto(hdr + payload, (dst_ip, dst_port))
        req_id += 1
        time.sleep(0.002)
print(f"sent_chunks={total_chunks}")
PY

echo "[1/7] ensure node2 afxdp forwarding is enabled"
FORWARD_ENABLE=1 FORWARD_IP="${FORWARD_IP}" FORWARD_PORT="${RECV_PORT}" \
SPPV2_WIDTH_CHUNKS="${WIDTH_CHUNKS}" \
bash "${ROOT_DIR}/scripts/enable_node2_vmmu_afxdp.sh"

echo "[2/7] deploy sender/receiver helpers"
"${DOCKER_CMD[@]}" cp "${TMP_RECV_PY}" "${EDGE2}:/tmp/sppv2_recv.py"
"${DOCKER_CMD[@]}" cp "${TMP_SEND_PY}" "${EDGE1}:/tmp/sppv2_send.py"

echo "[3/7] start receiver on ${RECV_NODE}:${RECV_PORT}"
"${DOCKER_CMD[@]}" cp "${TMP_RECV_PY}" "${RECV_NODE}:/tmp/sppv2_recv.py"
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[s]ppv2_recv.py' || true; rm -f /tmp/sppv2_recv.pgm /tmp/sppv2_recv_meta.json /tmp/sppv2_recv.log"
"${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
  "python3 /tmp/sppv2_recv.py '${SESSION_ID}' '${REGION_ID}' '${GENERATION}' '${WIDTH_CHUNKS}' '${HEIGHT_CHUNKS}' '${TILE_SIZE}' '${RECV_PORT}' 20 /tmp/sppv2_recv.pgm /tmp/sppv2_recv_meta.json >/tmp/sppv2_recv.log 2>&1"
sleep 1

echo "[4/7] send tiled image from ${EDGE1} -> ${DST_IP}:${DST_PORT}"
"${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
  "python3 /tmp/sppv2_send.py '${DST_IP}' '${DST_PORT}' '${IMG_W}' '${IMG_H}' '${TILE_SIZE}' '${SESSION_ID}' '${REGION_ID}' '${GENERATION}' /tmp/sppv2_input.pgm /tmp/sppv2_expected.pgm"

echo "[5/7] wait receiver completion"
for _ in $(seq 1 30); do
  if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/sppv2_recv_meta.json; then
    break
  fi
  sleep 1
done
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/sppv2_recv_meta.json

echo "[6/7] collect artifacts"
"${DOCKER_CMD[@]}" cp "${EDGE1}:/tmp/sppv2_input.pgm" "${OUT_DIR}/input.pgm"
"${DOCKER_CMD[@]}" cp "${EDGE1}:/tmp/sppv2_expected.pgm" "${OUT_DIR}/expected.pgm"
"${DOCKER_CMD[@]}" cp "${RECV_NODE}:/tmp/sppv2_recv.pgm" "${OUT_DIR}/received.pgm"
"${DOCKER_CMD[@]}" cp "${RECV_NODE}:/tmp/sppv2_recv_meta.json" "${OUT_DIR}/received_meta.json"
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "tail -n 40 /tmp/sppv2_recv.log || true"
"${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "tail -n 40 /tmp/node2_afxdp_eth1.log || true"

echo "[7/7] compare expected vs received"
python3 - <<PY
import json
from pathlib import Path

out_dir = Path("${OUT_DIR}")

def read_pgm(path):
    with open(path, "rb") as f:
        if f.readline().strip() != b"P5":
            raise ValueError("bad pgm magic")
        dims = f.readline().strip().split()
        w, h = int(dims[0]), int(dims[1])
        maxv = int(f.readline().strip())
        if maxv != 255:
            raise ValueError("unsupported max value")
        data = f.read()
        if len(data) != w * h:
            raise ValueError("bad pgm data size")
    return w, h, data

_, _, exp = read_pgm(out_dir / "expected.pgm")
_, _, rcv = read_pgm(out_dir / "received.pgm")
meta = json.loads((out_dir / "received_meta.json").read_text(encoding="utf-8"))

if len(exp) != len(rcv):
    raise SystemExit("FAIL: received image size mismatch")

sq = 0
max_diff = 0
for a, b in zip(exp, rcv):
    d = abs(a - b)
    sq += d * d
    if d > max_diff:
        max_diff = d
mse = sq / len(exp)
print(f"received_chunks={meta['received_chunks']}/{meta['expected_chunks']}")
print(f"mse={mse:.3f}")
print(f"max_diff={max_diff}")
if meta["received_chunks"] != meta["expected_chunks"]:
    raise SystemExit("FAIL: chunk count mismatch")
if max_diff != 0:
    raise SystemExit("FAIL: received image does not match expected")
print("PASS: image e2e via node2 afxdp+sppv2 path")
PY

echo "PASS: artifacts saved in ${OUT_DIR}"
rm -f "${TMP_RECV_PY}" "${TMP_SEND_PY}"
