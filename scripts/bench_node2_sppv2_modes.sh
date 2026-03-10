#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
EDGE1="${EDGE1:-vmmu-edge-dpdk1}"
NODE2="${NODE2:-vmmu-net-ebpf2}"
RECV_NODE="${RECV_NODE:-vmmu-net-ebpf3}"
DST_IP="${DST_IP:-10.88.34.2}"
DST_PORT="${DST_PORT:-9000}"
FORWARD_IP="${FORWARD_IP:-10.88.23.2}"
RECV_PORT="${RECV_PORT:-9200}"
COUNT="${COUNT:-40000}"
WIDTH_CHUNKS="${WIDTH_CHUNKS:-64}"
TOTAL_CHUNKS="${TOTAL_CHUNKS:-4096}"
PAYLOAD_BYTES="${PAYLOAD_BYTES:-1024}"
APP_BYTES="${APP_BYTES:-1088}"
OUT_DIR="${OUT_DIR:-/tmp/sppv2_mode_bench}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

mkdir -p "${OUT_DIR}"
RESULTS_TSV="${OUT_DIR}/results.tsv"
echo -e "mode\tsppv2_enable\tsppv2_mode\trx_count\trx_pps\trx_bps\trx_mbps\tsend_pps\tsend_bps\tsend_mbps\tnode2_fwd\tnode2_spp1\tnode2_spp2\tnode2_spp3" > "${RESULTS_TSV}"

run_mode() {
  local mode_name="$1"
  local spp_enable="$2"
  local spp_mode="$3"
  local sid rid recv_py send_py recv_json send_log rx_count rx_pps rx_bps rx_mbps send_pps send_bps send_mbps node2_line node2_fwd spp1 spp2 spp3

  sid="$(( (RANDOM << 16 | RANDOM) & 0xFFFF ))"
  rid="$(( (RANDOM << 16) | RANDOM ))"
  recv_py="/tmp/sppv2_mode_recv_${sid}.py"
  send_py="/tmp/sppv2_mode_send_${sid}.py"
  recv_json="/tmp/sppv2_mode_recv_${sid}.json"
  send_log="/tmp/sppv2_mode_send_${sid}.log"

  echo "[mode:${mode_name}] enable node2 afxdp (spp_enable=${spp_enable}, spp_mode=${spp_mode})"
  FORWARD_ENABLE=1 FORWARD_IP="${FORWARD_IP}" FORWARD_PORT="${RECV_PORT}" \
  SPPV2_ENABLE="${spp_enable}" SPPV2_MODE="${spp_mode}" SPPV2_WIDTH_CHUNKS="${WIDTH_CHUNKS}" \
  bash "${ROOT_DIR}/scripts/enable_node2_vmmu_afxdp.sh" >/dev/null
  sleep 1

  cat > "${recv_py}" <<'PY'
#!/usr/bin/env python3
import json, socket, sys, time
port = int(sys.argv[1]); timeout_s = float(sys.argv[2]); out = sys.argv[3]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", port))
s.settimeout(0.5)
start = time.time()
first = None
cnt = 0
while time.time() - start < timeout_s:
    try:
        _d, _a = s.recvfrom(4096)
        now = time.time()
        if first is None:
            first = now
        cnt += 1
    except socket.timeout:
        pass
end = time.time()
dur = max(end - (first if first is not None else start), 1e-9)
with open(out, "w", encoding="utf-8") as f:
    json.dump({"rx_count": cnt, "duration_s": dur}, f)
PY

  cat > "${send_py}" <<'PY'
#!/usr/bin/env python3
import socket, struct, sys, time
dst_ip = sys.argv[1]; dst_port = int(sys.argv[2]); cnt = int(sys.argv[3])
sid = int(sys.argv[4]) & 0xFFFF; rid = int(sys.argv[5]) & 0xFFFFFFFF
width = int(sys.argv[6]); total = int(sys.argv[7]); payload_bytes = int(sys.argv[8])
fmt = '<IBBHII16sQIIIHHHHHH'
MAGIC=0x46524354; VER=1; OP=2
payload = bytes((i & 0xFF) for i in range(payload_bytes))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
start = time.time()
for i in range(cnt):
    cid = i % total
    hdr = struct.pack(fmt, MAGIC, VER, OP, 0, i + 1, 0, b'\x00' * 16, 0, 0,
                      payload_bytes, rid, 1, cid, total, payload_bytes, 0, sid)
    s.sendto(hdr + payload, (dst_ip, dst_port))
end = time.time()
dur = max(end - start, 1e-9)
print(f"send_count={cnt}")
print(f"send_duration_s={dur:.6f}")
print(f"send_pps={cnt/dur:.2f}")
PY

  "${DOCKER_CMD[@]}" cp "${recv_py}" "${RECV_NODE}:/tmp/sppv2_mode_recv.py"
  "${DOCKER_CMD[@]}" cp "${send_py}" "${EDGE1}:/tmp/sppv2_mode_send.py"
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" bash -lc "pkill -f '[s]ppv2_mode_recv.py' || true; rm -f '${recv_json}'"
  "${DOCKER_CMD[@]}" exec -d "${RECV_NODE}" bash -lc "python3 /tmp/sppv2_mode_recv.py '${RECV_PORT}' '8' '${recv_json}' >/tmp/sppv2_mode_recv.log 2>&1"
  sleep 1
  "${DOCKER_CMD[@]}" exec "${EDGE1}" bash -lc "python3 /tmp/sppv2_mode_send.py '${DST_IP}' '${DST_PORT}' '${COUNT}' '${sid}' '${rid}' '${WIDTH_CHUNKS}' '${TOTAL_CHUNKS}' '${PAYLOAD_BYTES}'" | tee "${send_log}" >/dev/null

  for _ in $(seq 1 12); do
    if "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"; then
      break
    fi
    sleep 1
  done
  "${DOCKER_CMD[@]}" exec "${RECV_NODE}" test -f "${recv_json}"

  rx_count="$("${DOCKER_CMD[@]}" exec -i "${RECV_NODE}" python3 - <<PY
import json
with open("${recv_json}", "r", encoding="utf-8") as f:
    d = json.load(f)
print(d["rx_count"])
PY
)"
  rx_pps="$("${DOCKER_CMD[@]}" exec -i "${RECV_NODE}" python3 - <<PY
import json
with open("${recv_json}", "r", encoding="utf-8") as f:
    d = json.load(f)
dur = d["duration_s"] if d["duration_s"] > 0 else 1e-9
print(f"{d['rx_count']/dur:.2f}")
PY
)"
  send_pps="$(awk -F= '/^send_pps=/{print $2}' "${send_log}" | tail -n1)"
  rx_bps="$(awk -v pps="${rx_pps}" -v b="${APP_BYTES}" 'BEGIN{printf "%.2f", pps*b*8}')"
  rx_mbps="$(awk -v bps="${rx_bps}" 'BEGIN{printf "%.3f", bps/1000000.0}')"
  send_bps="$(awk -v pps="${send_pps}" -v b="${APP_BYTES}" 'BEGIN{printf "%.2f", pps*b*8}')"
  send_mbps="$(awk -v bps="${send_bps}" 'BEGIN{printf "%.3f", bps/1000000.0}')"

  node2_line="$("${DOCKER_CMD[@]}" exec "${NODE2}" bash -lc "grep 'afxdp if=eth1' /tmp/node2_afxdp_eth1.log | tail -n1")"
  node2_fwd="$(echo "${node2_line}" | sed -n 's/.* fwd=\([0-9]\+\).*/\1/p')"
  spp1="$(echo "${node2_line}" | sed -n 's/.* spp1=\([0-9]\+\/[0-9]\+\).*/\1/p')"
  spp2="$(echo "${node2_line}" | sed -n 's/.* spp2=\([0-9]\+\/[0-9]\+\).*/\1/p')"
  spp3="$(echo "${node2_line}" | sed -n 's/.* spp3=\([0-9]\+\/[0-9]\+\).*/\1/p')"

  echo -e "${mode_name}\t${spp_enable}\t${spp_mode}\t${rx_count}\t${rx_pps}\t${rx_bps}\t${rx_mbps}\t${send_pps}\t${send_bps}\t${send_mbps}\t${node2_fwd}\t${spp1}\t${spp2}\t${spp3}" >> "${RESULTS_TSV}"
}

run_mode "no_sppv2" "0" "2"
run_mode "sppv2_1x1" "1" "1"
run_mode "sppv2_2x2" "1" "2"
run_mode "sppv2_3x3" "1" "3"

echo "=== SPPv2 mode benchmark ==="
column -t -s $'\t' "${RESULTS_TSV}"
echo "results saved: ${RESULTS_TSV}"
