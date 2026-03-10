#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
EDGE1="${EDGE1:-vmmu-edge-dpdk1}"
RECV_NODE="${RECV_NODE:-vmmu-net-ebpf3}"
NODE2="${NODE2:-vmmu-net-ebpf2}"
DST_IP="${DST_IP:-10.88.23.2}"
RECV_IP="${RECV_IP:-10.88.23.2}"
INGRESS_PORT="${INGRESS_PORT:-9000}"
SPP_RECV_PORT="${SPP_RECV_PORT:-9100}"
OUT_DIR="${OUT_DIR:-/tmp/cloud_vs_spp_task}"

IMG_W="${IMG_W:-256}"
IMG_H="${IMG_H:-256}"
TILE="${TILE:-32}"
GEN="${GEN:-11}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

mkdir -p "${OUT_DIR}"

WIDTH_CHUNKS=$((IMG_W / TILE))
HEIGHT_CHUNKS=$((IMG_H / TILE))
TOTAL_CHUNKS=$((WIDTH_CHUNKS * HEIGHT_CHUNKS))
SESSION_ID="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
REGION_ID="$(( (RANDOM << 16) | RANDOM ))"

SENDER_PY="/tmp/cvspp_sender_${SESSION_ID}.py"
RECV_PY="/tmp/cvspp_recv_${SESSION_ID}.py"

cat > "${SENDER_PY}" <<'PY'
#!/usr/bin/env python3
import socket, struct, sys, time, json
dst_ip=sys.argv[1]; dst_port=int(sys.argv[2])
img_w=int(sys.argv[3]); img_h=int(sys.argv[4]); tile=int(sys.argv[5])
sid=int(sys.argv[6]); rid=int(sys.argv[7]); gen=int(sys.argv[8]); out=sys.argv[9]
fmt='<IBBHII16sQIIIHHHHHH'
MAGIC=0x46524354; VER=1; OP=2
payload_bytes=tile*tile
w_chunks=img_w//tile; h_chunks=img_h//tile; total=w_chunks*h_chunks
img=bytearray(img_w*img_h)
for y in range(img_h):
    for x in range(img_w):
        img[y*img_w+x]=(x*5+y*3) & 0xFF
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
req=1
t0=time.time()
for r in range(h_chunks):
    for c in range(w_chunks):
        cid=r*w_chunks+c
        tile_buf=bytearray(payload_bytes)
        for ty in range(tile):
            src=(r*tile+ty)*img_w+c*tile
            dst=ty*tile
            tile_buf[dst:dst+tile]=img[src:src+tile]
        hdr=struct.pack(fmt,MAGIC,VER,OP,0,req,0,b'\x00'*16,0,0,payload_bytes,rid,gen,cid,total,payload_bytes,0,sid)
        s.sendto(hdr+bytes(tile_buf),(dst_ip,dst_port))
        req+=1
        time.sleep(0.001)
t1=time.time()
with open(out,"w",encoding="utf-8") as f:
    json.dump({"send_sec":t1-t0,"total_chunks":total},f)
PY

cat > "${RECV_PY}" <<'PY'
#!/usr/bin/env python3
import json, socket, struct, sys, time
mode=sys.argv[1] # cloud or spp
port=int(sys.argv[2]); sid=int(sys.argv[3]); rid=int(sys.argv[4]); gen=int(sys.argv[5])
img_w=int(sys.argv[6]); img_h=int(sys.argv[7]); tile=int(sys.argv[8]); timeout_s=float(sys.argv[9]); out=sys.argv[10]
fmt='<IBBHII16sQIIIHHHHHH'
hdr_len=struct.calcsize(fmt)
payload_bytes=tile*tile
w_chunks=img_w//tile; h_chunks=img_h//tile; total=w_chunks*h_chunks
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("0.0.0.0",port)); s.settimeout(0.5)
chunks={}
t_start=time.time(); t_first=None
while time.time()-t_start<timeout_s and len(chunks)<total:
    try:
        data,_=s.recvfrom(4096)
    except socket.timeout:
        continue
    if len(data)<hdr_len+1: continue
    h=struct.unpack(fmt,data[:hdr_len])
    magic,ver,op,_,_,_,_,_,_,_,rr,gg,cid,tt,dlen,_,ss=h
    if magic!=0x46524354 or ver!=1 or op not in (2,5): continue
    if ss!=sid or rr!=rid or gg!=gen: continue
    if tt!=total or cid>=total: continue
    body=data[hdr_len:hdr_len+dlen]
    if len(body)!=dlen or dlen!=payload_bytes: continue
    if t_first is None: t_first=time.time()
    chunks[cid]=body
t_recv_done=time.time()
img=bytearray(img_w*img_h)
for cid,p in chunks.items():
    r=cid//w_chunks; c=cid%w_chunks
    for ty in range(tile):
        dst=(r*tile+ty)*img_w+c*tile
        src=ty*tile
        img[dst:dst+tile]=p[src:src+tile]
if mode=="cloud":
    for i,b in enumerate(img):
        img[i]=(255-b) & 0xFF
# validate expected is inverted original formula
ok=1
for y in range(img_h):
    for x in range(img_w):
        exp=(255-((x*5+y*3)&0xFF)) & 0xFF
        if img[y*img_w+x]!=exp:
            ok=0
            break
    if ok==0: break
with open(out,"w",encoding="utf-8") as f:
    json.dump({
      "mode":mode,
      "recv_chunks":len(chunks),
      "expected_chunks":total,
      "ok":ok,
      "ttfr_ms":((t_first-t_start)*1000.0 if t_first else -1.0),
      "ttc_ms":((t_recv_done-t_start)*1000.0)
    },f)
PY

echo "[1/4] deploy helper scripts"
"${DOCKER_CMD[@]}" cp "${SENDER_PY}" "${EDGE1}:/tmp/cvspp_sender.py"
"${DOCKER_CMD[@]}" cp "${RECV_PY}" "${RECV_NODE}:/tmp/cvspp_recv.py"

echo "[2/4] run cloud-only case (no node2 afxdp)"
bash "${ROOT_DIR}/scripts/disable_node2_vmmu_afxdp.sh" >/dev/null || true
"${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc "ip route add 10.88.23.0/24 via 10.88.11.1 2>/dev/null || true"
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[c]vspp_recv.py' || true; rm -f /tmp/cvspp_cloud.json"
"${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
  "python3 /tmp/cvspp_recv.py cloud '${INGRESS_PORT}' '${SESSION_ID}' '${REGION_ID}' '${GEN}' '${IMG_W}' '${IMG_H}' '${TILE}' 20 /tmp/cvspp_cloud.json >/tmp/cvspp_cloud.log 2>&1"
sleep 1
"${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
  "python3 /tmp/cvspp_sender.py '${DST_IP}' '${INGRESS_PORT}' '${IMG_W}' '${IMG_H}' '${TILE}' '${SESSION_ID}' '${REGION_ID}' '${GEN}' /tmp/cvspp_send_cloud.json"
for _ in $(seq 1 30); do
  if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/cvspp_cloud.json; then break; fi
  sleep 1
done
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/cvspp_cloud.json

echo "[3/4] run spp in-network case (node2 afxdp forward+process)"
FORWARD_ENABLE=1 FORWARD_IP="${RECV_IP}" FORWARD_PORT="${SPP_RECV_PORT}" \
SPPV2_ENABLE=1 SPPV2_MODE=2 SPPV2_WIDTH_CHUNKS="${WIDTH_CHUNKS}" \
bash "${ROOT_DIR}/scripts/enable_node2_vmmu_afxdp.sh" >/dev/null
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[c]vspp_recv.py' || true; rm -f /tmp/cvspp_spp.json"
"${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
  "python3 /tmp/cvspp_recv.py spp '${SPP_RECV_PORT}' '${SESSION_ID}' '${REGION_ID}' '${GEN}' '${IMG_W}' '${IMG_H}' '${TILE}' 20 /tmp/cvspp_spp.json >/tmp/cvspp_spp.log 2>&1"
sleep 1
"${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
  "python3 /tmp/cvspp_sender.py '${DST_IP}' '${INGRESS_PORT}' '${IMG_W}' '${IMG_H}' '${TILE}' '${SESSION_ID}' '${REGION_ID}' '${GEN}' /tmp/cvspp_send_spp.json"
for _ in $(seq 1 30); do
  if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/cvspp_spp.json; then break; fi
  sleep 1
done
"${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f /tmp/cvspp_spp.json

echo "[4/4] summarize"
"${DOCKER_CMD[@]}" cp "${RECV_NODE}:/tmp/cvspp_cloud.json" "${OUT_DIR}/cloud.json"
"${DOCKER_CMD[@]}" cp "${RECV_NODE}:/tmp/cvspp_spp.json" "${OUT_DIR}/spp.json"
python3 - <<PY
import json
from pathlib import Path
p=Path("${OUT_DIR}")
cloud=json.loads((p/"cloud.json").read_text())
spp=json.loads((p/"spp.json").read_text())
print("mode,ok,recv_chunks,expected_chunks,ttfr_ms,ttc_ms")
print(f"cloud,{cloud['ok']},{cloud['recv_chunks']},{cloud['expected_chunks']},{cloud['ttfr_ms']:.3f},{cloud['ttc_ms']:.3f}")
print(f"spp,{spp['ok']},{spp['recv_chunks']},{spp['expected_chunks']},{spp['ttfr_ms']:.3f},{spp['ttc_ms']:.3f}")
if cloud["ok"] != 1 or spp["ok"] != 1:
    raise SystemExit("FAIL: correctness check failed")
speed=(cloud["ttc_ms"]-spp["ttc_ms"])/cloud["ttc_ms"]*100.0 if cloud["ttc_ms"]>0 else 0.0
print(f"ttc_improvement_pct={speed:.2f}")
PY
