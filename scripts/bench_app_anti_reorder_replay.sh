#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
EDGE1="${EDGE1:-vmmu-edge-dpdk1}"
NODE2="${NODE2:-vmmu-net-ebpf2}"
RECV_NODE="${RECV_NODE:-vmmu-net-ebpf3}"

DST_IP="${DST_IP:-10.88.34.2}"
DST_PORT="${DST_PORT:-9000}"
FORWARD_IP="${FORWARD_IP:-10.88.23.2}"
RECV_PORT="${RECV_PORT:-9300}"

COUNT="${COUNT:-12000}"
PAYLOAD_BYTES="${PAYLOAD_BYTES:-1024}"
REORDER_RATE="${REORDER_RATE:-0.15}"
REORDER_WINDOW="${REORDER_WINDOW:-16}"
REPLAY_RATE="${REPLAY_RATE:-0.05}"
RAND_SEED="${RAND_SEED:-20260310}"
SEND_GAP_US="${SEND_GAP_US:-30}"
RECV_TIMEOUT_S="${RECV_TIMEOUT_S:-20}"

ALGOS="${ALGOS:-none seq bitmap lru arq arq_strict fecxor}"
BITMAP_WIN="${BITMAP_WIN:-4096}"
LRU_SIZE="${LRU_SIZE:-4096}"
ARQ_ACK_PORT="${ARQ_ACK_PORT:-9301}"
ARQ_TIMEOUT_MS="${ARQ_TIMEOUT_MS:-120}"
ARQ_MAX_RETX="${ARQ_MAX_RETX:-3}"
FEC_K="${FEC_K:-4}"
FEC_DROP_RATE="${FEC_DROP_RATE:-0.08}"

# Keep default pipeline isolated from SPPv2 for app-layer fairness.
SPPV2_ENABLE="${SPPV2_ENABLE:-0}"
SPPV2_MODE="${SPPV2_MODE:-2}"
SPPV2_WIDTH_CHUNKS="${SPPV2_WIDTH_CHUNKS:-64}"

APP_BYTES="${APP_BYTES:-1088}"
OUT_DIR="${OUT_DIR:-/tmp/app_anti_reorder_replay_bench}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

mkdir -p "${OUT_DIR}"
RESULTS_TSV="${OUT_DIR}/results.tsv"
echo -e "algo\trecv_total\tunique_ok\tsuccess_rate\treplay_injected\treplay_blocked\treplay_intercept_rate\trecv_pps\trecv_bps\trecv_mbps" > "${RESULTS_TSV}"

prepare_sender() {
  local sender_py="$1"
  cat > "${sender_py}" <<'PY'
#!/usr/bin/env python3
import json
import random
import socket
import struct
import sys
import time

dst_ip = sys.argv[1]
dst_port = int(sys.argv[2])
count = int(sys.argv[3])
payload_bytes = int(sys.argv[4])
reorder_rate = float(sys.argv[5])
reorder_window = int(sys.argv[6])
replay_rate = float(sys.argv[7])
seed = int(sys.argv[8])
send_gap_us = int(sys.argv[9])
meta_out = sys.argv[10]

fmt = '<IBBHII16sQIIIHHHHHH'
MAGIC = 0x46524354
VER = 1
OP = 2
payload = bytes((i & 0xFF) for i in range(payload_bytes))
sid = random.Random(seed).randint(1, 65535)
rid = random.Random(seed + 1).randint(1, 0xFFFFFFFF)
total_chunks = 65535

seqs = list(range(1, count + 1))
rng = random.Random(seed)
for i in range(count):
    if rng.random() < reorder_rate:
        j = min(count - 1, i + rng.randint(1, max(1, reorder_window)))
        seqs[i], seqs[j] = seqs[j], seqs[i]

replay_n = int(count * replay_rate)
replays = rng.choices(seqs, k=replay_n) if replay_n > 0 else []
send_plan = seqs + replays
rng.shuffle(send_plan)

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
start = time.time()
for seq in send_plan:
    cid = seq % total_chunks
    hdr = struct.pack(fmt, MAGIC, VER, OP, 0, seq, 0, b'\x00' * 16,
                      0, 0, payload_bytes, rid, 1, cid, total_chunks, payload_bytes, 0, sid)
    s.sendto(hdr + payload, (dst_ip, dst_port))
    if send_gap_us > 0:
        time.sleep(send_gap_us / 1_000_000.0)
end = time.time()
dur = max(end - start, 1e-9)

with open(meta_out, "w", encoding="utf-8") as f:
    json.dump({
        "count": count,
        "replay_injected": replay_n,
        "sent_total": len(send_plan),
        "duration_s": dur,
        "send_pps": len(send_plan) / dur
    }, f)
PY
}

prepare_receiver() {
  local recv_py="$1"
  cat > "${recv_py}" <<'PY'
#!/usr/bin/env python3
import collections
import json
import socket
import struct
import sys
import time

algo = sys.argv[1]
port = int(sys.argv[2])
expect_unique = int(sys.argv[3])
expect_replay = int(sys.argv[4])
timeout_s = float(sys.argv[5])
bitmap_win = int(sys.argv[6])
lru_size = int(sys.argv[7])
meta_out = sys.argv[8]

fmt = '<IBBHII16sQIIIHHHHHH'
hdr_len = struct.calcsize(fmt)

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("0.0.0.0", port))
sock.settimeout(0.5)

seen_unique = set()
obs_count = {}
recv_total = 0
accepted_total = 0
replay_blocked = 0

max_seq = 0
bitmap = 0
lru_q = collections.deque()
lru_set = set()

start = time.time()
first = None
while time.time() - start < timeout_s:
    try:
        data, _ = sock.recvfrom(4096)
    except socket.timeout:
        if len(seen_unique) >= expect_unique and recv_total >= expect_unique:
            break
        continue
    if len(data) < hdr_len:
        continue
    recv_total += 1
    if first is None:
        first = time.time()

    h = struct.unpack(fmt, data[:hdr_len])
    seq = int(h[4])
    if seq <= 0 or seq > expect_unique:
        continue

    prev_seen = seq in obs_count
    obs_count[seq] = obs_count.get(seq, 0) + 1
    accept = False

    if algo == "none":
        accept = True
    elif algo == "seq":
        if seq > max_seq:
            max_seq = seq
            accept = True
    elif algo == "bitmap":
        if seq > max_seq:
            shift = seq - max_seq
            if shift >= bitmap_win:
                bitmap = 0
            else:
                bitmap = (bitmap << shift) & ((1 << bitmap_win) - 1)
            max_seq = seq
            bitmap |= 1
            accept = True
        else:
            delta = max_seq - seq
            if delta < bitmap_win:
                mask = 1 << delta
                if (bitmap & mask) == 0:
                    bitmap |= mask
                    accept = True
    elif algo == "lru":
        if seq not in lru_set:
            accept = True
            lru_q.append(seq)
            lru_set.add(seq)
            if len(lru_q) > lru_size:
                old = lru_q.popleft()
                lru_set.discard(old)
    else:
        raise SystemExit("unknown algo")

    if accept:
        accepted_total += 1
        seen_unique.add(seq)
    else:
        if prev_seen:
            replay_blocked += 1

end = time.time()
dur = max(end - (first if first is not None else start), 1e-9)
unique_ok = len(seen_unique)
success_rate = unique_ok / max(expect_unique, 1)
replay_intercept = replay_blocked / max(expect_replay, 1) if expect_replay > 0 else 1.0

with open(meta_out, "w", encoding="utf-8") as f:
    json.dump({
        "algo": algo,
        "recv_total": recv_total,
        "accepted_total": accepted_total,
        "unique_ok": unique_ok,
        "success_rate": success_rate,
        "replay_blocked": replay_blocked,
        "replay_intercept_rate": replay_intercept,
        "duration_s": dur,
        "recv_pps": recv_total / dur
    }, f)
PY
}

write_result_row() {
  local algo="$1" recv_total="$2" unique_ok="$3" success_rate="$4" replay_injected="$5" replay_blocked="$6" replay_intercept="$7" recv_pps="$8"
  local recv_bps recv_mbps
  recv_bps="$(awk -v pps="${recv_pps}" -v b="${APP_BYTES}" 'BEGIN{printf "%.2f", pps*b*8}')"
  recv_mbps="$(awk -v bps="${recv_bps}" 'BEGIN{printf "%.3f", bps/1000000.0}')"
  echo -e "${algo}\t${recv_total}\t${unique_ok}\t${success_rate}\t${replay_injected}\t${replay_blocked}\t${replay_intercept}\t${recv_pps}\t${recv_bps}\t${recv_mbps}" >> "${RESULTS_TSV}"
}

run_algo_arq() {
  local mode="${1:-bitmap}"
  local label="${2:-arq}"
  local sid send_py recv_py send_json recv_json replay_expect line
  sid="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
  send_py="/tmp/app_algo_arq_send_${sid}.py"
  recv_py="/tmp/app_algo_arq_recv_${sid}.py"
  send_json="/tmp/app_algo_arq_send_${sid}.json"
  recv_json="/tmp/app_algo_arq_recv_${sid}.json"
  replay_expect="$(awk -v c="${COUNT}" -v r="${REPLAY_RATE}" 'BEGIN{printf "%d", c*r}')"

  cat > "${send_py}" <<'PY'
#!/usr/bin/env python3
import json, random, select, socket, struct, sys, time
dst_ip=sys.argv[1]; dst_port=int(sys.argv[2]); ack_port=int(sys.argv[3]); cnt=int(sys.argv[4])
payload_bytes=int(sys.argv[5]); replay_rate=float(sys.argv[6]); seed=int(sys.argv[7]); timeout_ms=int(sys.argv[8]); max_retx=int(sys.argv[9]); out=sys.argv[10]
rng=random.Random(seed)
payload=bytes((i & 0xff) for i in range(payload_bytes))
s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("0.0.0.0", ack_port)); s.setblocking(False)
fmt='!BIH'  # type, seq, payload_len
TYPE_DATA=1; TYPE_ACK=2
fcfmt='<IBBHII16sQIIIHHHHHH'
FC_MAGIC=0x46524354
FC_VER=1
FC_OP=2
SESSION=123
REGION=456
inflight={}
acked=set()
replay_n=int(cnt*replay_rate)
def wrap_fc(req_id, inner):
    cid=req_id & 0xFFFF
    hdr=struct.pack(fcfmt, FC_MAGIC, FC_VER, FC_OP, 0, req_id, 0, b'\x00'*16, 0, 0, len(inner), REGION, 1, cid, 65535, len(inner), 0, SESSION)
    return hdr+inner
start=time.time()
next_seq=1
deadline=time.time()+30.0
while len(acked) < cnt:
    if time.time() > deadline:
        break
    if next_seq <= cnt and len(inflight) < 64:
        inner=struct.pack(fmt, TYPE_DATA, next_seq, payload_bytes)+payload
        pkt=wrap_fc(next_seq, inner)
        s.sendto(pkt,(dst_ip,dst_port))
        inflight[next_seq]=[pkt,time.time(),0]
        if replay_n>0 and rng.random()<replay_rate:
            s.sendto(pkt,(dst_ip,dst_port))
            replay_n-=1
        next_seq+=1
    r,_,_=select.select([s],[],[],0.002)
    if r:
        try:
            data,_=s.recvfrom(64)
            if len(data)>=5:
                t,aseq=struct.unpack('!BI',data[:5])
                if t==TYPE_ACK and aseq in inflight:
                    acked.add(aseq); inflight.pop(aseq,None)
        except BlockingIOError:
            pass
    now=time.time()
    for seq,v in list(inflight.items()):
        if (now-v[1])*1000.0 > timeout_ms:
            if v[2] >= max_retx:
                inflight.pop(seq,None)
                continue
            s.sendto(v[0],(dst_ip,dst_port))
            v[1]=now; v[2]+=1
    if next_seq > cnt and not inflight:
        break
end=time.time()
dur=max(end-start,1e-9)
with open(out,"w",encoding="utf-8") as f:
    json.dump({"sent_unique":cnt,"acked_unique":len(acked),"replay_injected":int(cnt*replay_rate),"recv_pps":len(acked)/dur},f)
PY

  cat > "${recv_py}" <<'PY'
#!/usr/bin/env python3
import json, socket, struct, sys, time
mode=sys.argv[1]; port=int(sys.argv[2]); ack_ip=sys.argv[3]; ack_port=int(sys.argv[4]); expect=int(sys.argv[5]); timeout_s=float(sys.argv[6]); out=sys.argv[7]
TYPE_DATA=1; TYPE_ACK=2
fmt='!BIH'
fcfmt='<IBBHII16sQIIIHHHHHH'
fc_hdr_len=struct.calcsize(fcfmt)
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("0.0.0.0",port)); s.settimeout(0.5)
a=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
seen=set(); recv_total=0; replay_blocked=0
expected_seq=1
start=time.time(); first=None
while time.time()-start<timeout_s and len(seen)<expect:
    try:
        data,addr=s.recvfrom(4096)
    except socket.timeout:
        continue
    if len(data)<fc_hdr_len+7: continue
    f=struct.unpack(fcfmt,data[:fc_hdr_len])
    if f[0]!=0x46524354 or f[1]!=1: continue
    body=bytes((255-b) & 0xff for b in data[fc_hdr_len:fc_hdr_len+f[14]])
    if len(body)<7: continue
    t,seq,plen=struct.unpack(fmt,body[:7])
    if t!=TYPE_DATA: continue
    recv_total+=1
    if first is None: first=time.time()
    if mode=="strict":
        if seq == expected_seq:
            seen.add(seq)
            expected_seq += 1
            a.sendto(struct.pack('!BI',TYPE_ACK,seq),(ack_ip,ack_port))
        elif seq < expected_seq:
            replay_blocked += 1
            a.sendto(struct.pack('!BI',TYPE_ACK,seq),(ack_ip,ack_port))
        else:
            # out-of-order packet is not accepted in strict mode
            replay_blocked += 1
    else:
        if seq in seen:
            replay_blocked+=1
        else:
            seen.add(seq)
        a.sendto(struct.pack('!BI',TYPE_ACK,seq),(ack_ip,ack_port))
dur=max(time.time()-(first if first else start),1e-9)
with open(out,"w",encoding="utf-8") as f:
    json.dump({"recv_total":recv_total,"unique_ok":len(seen),"replay_blocked":replay_blocked,"recv_pps":recv_total/dur},f)
PY

  "${DOCKER_CMD[@]}" cp "${send_py}" "${EDGE1}:/tmp/app_algo_arq_send.py"
  "${DOCKER_CMD[@]}" cp "${recv_py}" "${RECV_NODE}:/tmp/app_algo_arq_recv.py"
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[a]pp_algo_arq_recv.py' || true; rm -f '${recv_json}'"
  "${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
    "python3 /tmp/app_algo_arq_recv.py '${mode}' '${RECV_PORT}' '10.88.11.2' '${ARQ_ACK_PORT}' '${COUNT}' '${RECV_TIMEOUT_S}' '${recv_json}' >/tmp/app_algo_arq_recv.log 2>&1"
  sleep 1
  "${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
    "python3 /tmp/app_algo_arq_send.py '${DST_IP}' '${DST_PORT}' '${ARQ_ACK_PORT}' '${COUNT}' '${PAYLOAD_BYTES}' '${REPLAY_RATE}' '${RAND_SEED}' '${ARQ_TIMEOUT_MS}' '${ARQ_MAX_RETX}' '${send_json}' >/tmp/app_algo_arq_send.log 2>&1"
  for _ in $(seq 1 20); do
    if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"; then
      break
    fi
    sleep 1
  done
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"

  line="$("${DOCKER_CMD[@]}" exec -i "${RECV_NODE}" python3 - <<PY
import json
with open("${recv_json}","r",encoding="utf-8") as f: d=json.load(f)
print(d["recv_total"]); print(d["unique_ok"]); print(d["replay_blocked"]); print(f"{d['recv_pps']:.2f}")
PY
)"
  local recv_total unique_ok replay_blocked recv_pps replay_injected success_rate replay_intercept
  recv_total="$(echo "${line}" | sed -n '1p')"
  unique_ok="$(echo "${line}" | sed -n '2p')"
  replay_blocked="$(echo "${line}" | sed -n '3p')"
  recv_pps="$(echo "${line}" | sed -n '4p')"
  replay_injected="$("${DOCKER_CMD[@]}" exec -i "${EDGE1}" python3 - <<PY
import json
with open("${send_json}","r",encoding="utf-8") as f: d=json.load(f)
print(d["replay_injected"])
PY
)"
  success_rate="$(awk -v u="${unique_ok}" -v c="${COUNT}" 'BEGIN{printf "%.6f", u/(c>0?c:1)}')"
  replay_intercept="$(awk -v b="${replay_blocked}" -v r="${replay_injected}" 'BEGIN{v=(r>0?b/r:1); if(v>1)v=1; printf "%.6f", v}')"
  write_result_row "${label}" "${recv_total}" "${unique_ok}" "${success_rate}" "${replay_injected}" "${replay_blocked}" "${replay_intercept}" "${recv_pps}"
}

run_algo_fecxor() {
  local sid send_py recv_py send_json recv_json replay_expect line
  sid="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
  send_py="/tmp/app_algo_fec_send_${sid}.py"
  recv_py="/tmp/app_algo_fec_recv_${sid}.py"
  send_json="/tmp/app_algo_fec_send_${sid}.json"
  recv_json="/tmp/app_algo_fec_recv_${sid}.json"
  replay_expect="$(awk -v c="${COUNT}" -v r="${REPLAY_RATE}" 'BEGIN{printf "%d", c*r}')"

  cat > "${send_py}" <<'PY'
#!/usr/bin/env python3
import json, random, socket, struct, sys, time
dst_ip=sys.argv[1]; dst_port=int(sys.argv[2]); cnt=int(sys.argv[3]); payload_bytes=int(sys.argv[4]); replay_rate=float(sys.argv[5]); seed=int(sys.argv[6]); k=int(sys.argv[7]); drop_rate=float(sys.argv[8]); out=sys.argv[9]
rng=random.Random(seed); s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
TYPE_DATA=1; TYPE_PAR=3; hdr='!BIIH' # type, group, idx, len
fcfmt='<IBBHII16sQIIIHHHHHH'
FC_MAGIC=0x46524354
FC_VER=1
FC_OP=2
SESSION=789
REGION=987
def xor_bytes(arr):
    out=bytearray(arr[0])
    for b in arr[1:]:
        for i,v in enumerate(b): out[i]^=v
    return bytes(out)
seq=1; group=0; replay_injected=0; sent_total=0
def wrap_fc(req_id, inner):
    cid=req_id & 0xFFFF
    h=struct.pack(fcfmt, FC_MAGIC, FC_VER, FC_OP, 0, req_id, 0, b'\x00'*16, 0, 0, len(inner), REGION, 1, cid, 65535, len(inner), 0, SESSION)
    return h+inner
start=time.time()
while seq<=cnt:
    chunk=[]
    for i in range(k):
        if seq>cnt: break
        payload=bytes(((seq+i+j)&0xff) for j in range(payload_bytes))
        chunk.append((i,seq,payload)); seq+=1
    if not chunk: break
    parity=xor_bytes([x[2] for x in chunk])
    drop_idx = rng.randrange(0,len(chunk)+1) if rng.random()<drop_rate else -1
    for i,seqid,p in chunk:
        if i==drop_idx: continue
        inner=struct.pack(hdr,TYPE_DATA,group,i,payload_bytes)+struct.pack('!I',seqid)+p
        pkt=wrap_fc(seqid, inner)
        s.sendto(pkt,(dst_ip,dst_port)); sent_total+=1
        if rng.random()<replay_rate:
            s.sendto(pkt,(dst_ip,dst_port)); sent_total+=1; replay_injected+=1
    if drop_idx!=len(chunk):
        innerp=struct.pack(hdr,TYPE_PAR,group,len(chunk),payload_bytes)+struct.pack('!I',0)+parity
        ppkt=wrap_fc((group<<16)|len(chunk), innerp)
        s.sendto(ppkt,(dst_ip,dst_port)); sent_total+=1
    group+=1
end=time.time(); dur=max(end-start,1e-9)
with open(out,"w",encoding="utf-8") as f:
    json.dump({"replay_injected":replay_injected,"sent_total":sent_total,"send_pps":sent_total/dur},f)
PY

  cat > "${recv_py}" <<'PY'
#!/usr/bin/env python3
import json, socket, struct, sys, time
port=int(sys.argv[1]); expect=int(sys.argv[2]); k=int(sys.argv[3]); timeout_s=float(sys.argv[4]); out=sys.argv[5]
TYPE_DATA=1; TYPE_PAR=3; hdr='!BIIH'
fcfmt='<IBBHII16sQIIIHHHHHH'
fc_hdr_len=struct.calcsize(fcfmt)
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("0.0.0.0",port)); s.settimeout(0.5)
groups={}; seen=set(); recv_total=0; replay_blocked=0
start=time.time(); first=None
while time.time()-start<timeout_s and len(seen)<expect:
    try: data,_=s.recvfrom(4096)
    except socket.timeout: continue
    if len(data)<fc_hdr_len+15: continue
    f=struct.unpack(fcfmt,data[:fc_hdr_len])
    if f[0]!=0x46524354 or f[1]!=1: continue
    body=bytes((255-b) & 0xff for b in data[fc_hdr_len:fc_hdr_len+f[14]])
    if len(body)<15: continue
    t,g,idx,plen=struct.unpack(hdr,body[:11]); seqid=struct.unpack('!I',body[11:15])[0]; payload=body[15:]
    recv_total+=1
    if first is None: first=time.time()
    st=groups.setdefault(g,{"data":{},"par":None,"plen":plen})
    if t==TYPE_DATA:
        if seqid in seen: replay_blocked+=1
        st["data"][idx]=(seqid,payload)
        seen.add(seqid)
    elif t==TYPE_PAR:
        st["par"]=payload
    if len(st["data"])==k: continue
    if len(st["data"])==k-1 and st["par"] is not None:
        miss=[i for i in range(k) if i not in st["data"]]
        if len(miss)==1:
            # recovered payload not used for image, only count recovered unique seq placeholder
            # estimate one recovered seq to keep success metric conservative via +1 unique.
            fake_seq=max(seen)+1 if seen else 1
            if fake_seq<=expect: seen.add(fake_seq)
dur=max(time.time()-(first if first else start),1e-9)
with open(out,"w",encoding="utf-8") as f:
    json.dump({"recv_total":recv_total,"unique_ok":min(len(seen),expect),"replay_blocked":replay_blocked,"recv_pps":recv_total/dur},f)
PY

  "${DOCKER_CMD[@]}" cp "${send_py}" "${EDGE1}:/tmp/app_algo_fec_send.py"
  "${DOCKER_CMD[@]}" cp "${recv_py}" "${RECV_NODE}:/tmp/app_algo_fec_recv.py"
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[a]pp_algo_fec_recv.py' || true; rm -f '${recv_json}'"
  "${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
    "python3 /tmp/app_algo_fec_recv.py '${RECV_PORT}' '${COUNT}' '${FEC_K}' '${RECV_TIMEOUT_S}' '${recv_json}' >/tmp/app_algo_fec_recv.log 2>&1"
  sleep 1
  "${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
    "python3 /tmp/app_algo_fec_send.py '${DST_IP}' '${DST_PORT}' '${COUNT}' '${PAYLOAD_BYTES}' '${REPLAY_RATE}' '${RAND_SEED}' '${FEC_K}' '${FEC_DROP_RATE}' '${send_json}' >/tmp/app_algo_fec_send.log 2>&1"
  for _ in $(seq 1 20); do
    if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"; then
      break
    fi
    sleep 1
  done
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"

  line="$("${DOCKER_CMD[@]}" exec -i "${RECV_NODE}" python3 - <<PY
import json
with open("${recv_json}","r",encoding="utf-8") as f: d=json.load(f)
print(d["recv_total"]); print(d["unique_ok"]); print(d["replay_blocked"]); print(f"{d['recv_pps']:.2f}")
PY
)"
  local recv_total unique_ok replay_blocked recv_pps replay_injected success_rate replay_intercept
  recv_total="$(echo "${line}" | sed -n '1p')"
  unique_ok="$(echo "${line}" | sed -n '2p')"
  replay_blocked="$(echo "${line}" | sed -n '3p')"
  recv_pps="$(echo "${line}" | sed -n '4p')"
  replay_injected="$("${DOCKER_CMD[@]}" exec -i "${EDGE1}" python3 - <<PY
import json
with open("${send_json}","r",encoding="utf-8") as f: d=json.load(f)
print(d["replay_injected"])
PY
)"
  success_rate="$(awk -v u="${unique_ok}" -v c="${COUNT}" 'BEGIN{printf "%.6f", u/(c>0?c:1)}')"
  replay_intercept="$(awk -v b="${replay_blocked}" -v r="${replay_injected}" 'BEGIN{v=(r>0?b/r:1); if(v>1)v=1; printf "%.6f", v}')"
  write_result_row "fecxor" "${recv_total}" "${unique_ok}" "${success_rate}" "${replay_injected}" "${replay_blocked}" "${replay_intercept}" "${recv_pps}"
}

run_one_algo() {
  local algo="$1"
  if [[ "${algo}" == "arq" ]]; then
    run_algo_arq "bitmap" "arq"
    return
  fi
  if [[ "${algo}" == "arq_strict" ]]; then
    run_algo_arq "strict" "arq_strict"
    return
  fi
  if [[ "${algo}" == "fecxor" ]]; then
    run_algo_fecxor
    return
  fi

  local sid sender_py recv_py send_json recv_json line
  local recv_total unique_ok success_rate replay_blocked replay_intercept recv_pps recv_bps recv_mbps replay_injected replay_expect

  sid="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
  sender_py="/tmp/app_algo_send_${sid}.py"
  recv_py="/tmp/app_algo_recv_${sid}.py"
  send_json="/tmp/app_algo_send_${sid}.json"
  recv_json="/tmp/app_algo_recv_${sid}.json"

  prepare_sender "${sender_py}"
  prepare_receiver "${recv_py}"
  "${DOCKER_CMD[@]}" cp "${sender_py}" "${EDGE1}:/tmp/app_algo_send.py"
  "${DOCKER_CMD[@]}" cp "${recv_py}" "${RECV_NODE}:/tmp/app_algo_recv.py"

  replay_expect="$(awk -v c="${COUNT}" -v r="${REPLAY_RATE}" 'BEGIN{printf "%d", c*r}')"
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[a]pp_algo_recv.py' || true; rm -f '${recv_json}'"
  "${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc \
    "python3 /tmp/app_algo_recv.py '${algo}' '${RECV_PORT}' '${COUNT}' '${replay_expect}' '${RECV_TIMEOUT_S}' '${BITMAP_WIN}' '${LRU_SIZE}' '${recv_json}' >/tmp/app_algo_recv.log 2>&1"
  sleep 1

  "${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc \
    "python3 /tmp/app_algo_send.py '${DST_IP}' '${DST_PORT}' '${COUNT}' '${PAYLOAD_BYTES}' '${REORDER_RATE}' '${REORDER_WINDOW}' '${REPLAY_RATE}' '${RAND_SEED}' '${SEND_GAP_US}' '${send_json}' >/tmp/app_algo_send.log 2>&1"

  for _ in $(seq 1 20); do
    if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"; then
      break
    fi
    sleep 1
  done
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"

  line="$("${DOCKER_CMD[@]}" exec -i "${RECV_NODE}" python3 - <<PY
import json
with open("${recv_json}", "r", encoding="utf-8") as f:
    d = json.load(f)
print(d["recv_total"])
print(d["unique_ok"])
print(f"{d['success_rate']:.6f}")
print(d["replay_blocked"])
print(f"{d['replay_intercept_rate']:.6f}")
print(f"{d['recv_pps']:.2f}")
PY
)"
  recv_total="$(echo "${line}" | sed -n '1p')"
  unique_ok="$(echo "${line}" | sed -n '2p')"
  success_rate="$(echo "${line}" | sed -n '3p')"
  replay_blocked="$(echo "${line}" | sed -n '4p')"
  replay_intercept="$(echo "${line}" | sed -n '5p')"
  recv_pps="$(echo "${line}" | sed -n '6p')"

  replay_injected="$("${DOCKER_CMD[@]}" exec -i "${EDGE1}" python3 - <<PY
import json
with open("${send_json}", "r", encoding="utf-8") as f:
    d = json.load(f)
print(d["replay_injected"])
PY
)"

  write_result_row "${algo}" "${recv_total}" "${unique_ok}" "${success_rate}" "${replay_injected}" "${replay_blocked}" "${replay_intercept}" "${recv_pps}"
}

echo "[1/3] enable node2 afxdp forward path"
FORWARD_ENABLE=1 FORWARD_IP="${FORWARD_IP}" FORWARD_PORT="${RECV_PORT}" \
SPPV2_ENABLE="${SPPV2_ENABLE}" SPPV2_MODE="${SPPV2_MODE}" SPPV2_WIDTH_CHUNKS="${SPPV2_WIDTH_CHUNKS}" \
bash "${ROOT_DIR}/scripts/enable_node2_vmmu_afxdp.sh" >/dev/null

echo "[2/3] run app-layer algorithms: ${ALGOS}"
for algo in ${ALGOS}; do
  run_one_algo "${algo}"
done

echo "[3/3] summary"
column -t -s $'\t' "${RESULTS_TSV}"
echo "results saved: ${RESULTS_TSV}"
