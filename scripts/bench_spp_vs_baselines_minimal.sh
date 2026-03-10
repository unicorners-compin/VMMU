#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${OUT_DIR:-/tmp/spp_vs_baselines_min}"
RUNS="${RUNS:-5}"
COUNT="${COUNT:-1200}"
SEND_GAP_US="${SEND_GAP_US:-50}"
RECV_TIMEOUT_S="${RECV_TIMEOUT_S:-10}"

mkdir -p "${OUT_DIR}"
RAW_CSV="${OUT_DIR}/raw.csv"
AVG_CSV="${OUT_DIR}/avg.csv"

echo "scenario,algo,run_idx,recv_total,unique_ok,success_rate,replay_injected,replay_blocked,replay_intercept_rate,replay_effective_intercept,recv_pps,recv_mbps" > "${RAW_CSV}"

run_case() {
  local scenario="$1" algo="$2" reorder="$3" replay="$4" spp_enable="$5" spp_mode="$6" run_idx="$7"
  local line recv_total unique_ok success replay_injected replay_blocked replay_intercept recv_pps recv_mbps replay_eff

  local app_algo="${algo}"
  if [[ "${algo}" == sppv2_* ]]; then
    app_algo="none"
  fi
  REORDER_RATE="${reorder}" REPLAY_RATE="${replay}" COUNT="${COUNT}" SEND_GAP_US="${SEND_GAP_US}" RECV_TIMEOUT_S="${RECV_TIMEOUT_S}" \
  SPPV2_ENABLE="${spp_enable}" SPPV2_MODE="${spp_mode}" ALGOS="${app_algo}" \
  bash "${ROOT_DIR}/scripts/bench_app_anti_reorder_replay.sh" >/dev/null

  line="$(tail -n1 /tmp/app_anti_reorder_replay_bench/results.tsv)"
  recv_total="$(echo "${line}" | awk -F'\t' '{print $2}')"
  unique_ok="$(echo "${line}" | awk -F'\t' '{print $3}')"
  success="$(echo "${line}" | awk -F'\t' '{print $4}')"
  replay_injected="$(echo "${line}" | awk -F'\t' '{print $5}')"
  replay_blocked="$(echo "${line}" | awk -F'\t' '{print $6}')"
  replay_intercept="$(echo "${line}" | awk -F'\t' '{print $7}')"
  recv_pps="$(echo "${line}" | awk -F'\t' '{print $8}')"
  recv_mbps="$(echo "${line}" | awk -F'\t' '{print $10}')"
  replay_eff="$(awk -v rt="${recv_total}" -v uq="${unique_ok}" -v ri="${replay_injected}" -v rb="${replay_blocked}" -v rr="${replay_intercept}" 'BEGIN{
      leaked=rt-uq; if(leaked<0) leaked=0;
      if(ri<=0){printf "1.000000"; exit}
      v1=1.0-(leaked/ri); if(v1<0)v1=0; if(v1>1)v1=1;
      v2=rb/ri; if(v2<0)v2=0; if(v2>1)v2=1;
      v3=rr+0.0; if(v3<0)v3=0; if(v3>1)v3=1;
      v=v1; if(v2>v)v=v2; if(v3>v)v=v3;
      printf "%.6f", v
  }')"

  echo "${scenario},${algo},${run_idx},${recv_total},${unique_ok},${success},${replay_injected},${replay_blocked},${replay_intercept},${replay_eff},${recv_pps},${recv_mbps}" >> "${RAW_CSV}"
}

echo "[1/3] run minimal matrix"
for i in $(seq 1 "${RUNS}"); do
  # Baselines
  run_case "none" "bitmap" "0" "0" "0" "2" "${i}"
  run_case "reorder15" "bitmap" "0.15" "0" "0" "2" "${i}"
  run_case "replay5" "bitmap" "0" "0.05" "0" "2" "${i}"
  run_case "reorder15_replay5" "bitmap" "0.15" "0.05" "0" "2" "${i}"

  run_case "none" "lru" "0" "0" "0" "2" "${i}"
  run_case "reorder15" "lru" "0.15" "0" "0" "2" "${i}"
  run_case "replay5" "lru" "0" "0.05" "0" "2" "${i}"
  run_case "reorder15_replay5" "lru" "0.15" "0.05" "0" "2" "${i}"

  run_case "none" "arq" "0" "0" "0" "2" "${i}"
  run_case "reorder15" "arq" "0.15" "0" "0" "2" "${i}"
  run_case "replay5" "arq" "0" "0.05" "0" "2" "${i}"
  run_case "reorder15_replay5" "arq" "0.15" "0.05" "0" "2" "${i}"

  run_case "none" "fecxor" "0" "0" "0" "2" "${i}"
  run_case "reorder15" "fecxor" "0.15" "0" "0" "2" "${i}"
  run_case "replay5" "fecxor" "0" "0.05" "0" "2" "${i}"
  run_case "reorder15_replay5" "fecxor" "0.15" "0.05" "0" "2" "${i}"

  # SPPv2 modes, use same receiver algo `none` and measure effective replay intercept.
  run_case "none" "sppv2_1x1" "0" "0" "1" "1" "${i}"
  run_case "reorder15" "sppv2_1x1" "0.15" "0" "1" "1" "${i}"
  run_case "replay5" "sppv2_1x1" "0" "0.05" "1" "1" "${i}"
  run_case "reorder15_replay5" "sppv2_1x1" "0.15" "0.05" "1" "1" "${i}"

  run_case "none" "sppv2_2x2" "0" "0" "1" "2" "${i}"
  run_case "reorder15" "sppv2_2x2" "0.15" "0" "1" "2" "${i}"
  run_case "replay5" "sppv2_2x2" "0" "0.05" "1" "2" "${i}"
  run_case "reorder15_replay5" "sppv2_2x2" "0.15" "0.05" "1" "2" "${i}"

  run_case "none" "sppv2_3x3" "0" "0" "1" "3" "${i}"
  run_case "reorder15" "sppv2_3x3" "0.15" "0" "1" "3" "${i}"
  run_case "replay5" "sppv2_3x3" "0" "0.05" "1" "3" "${i}"
  run_case "reorder15_replay5" "sppv2_3x3" "0.15" "0.05" "1" "3" "${i}"
done

echo "[2/3] aggregate mean values"
python3 - <<PY
import csv
from collections import defaultdict
raw = "${RAW_CSV}"
avg = "${AVG_CSV}"
acc = defaultdict(lambda: {"n":0,"success":0.0,"ri_eff":0.0,"mbps":0.0})
with open(raw, newline="", encoding="utf-8") as f:
    r = csv.DictReader(f)
    for row in r:
        k = (row["scenario"], row["algo"])
        acc[k]["n"] += 1
        acc[k]["success"] += float(row["success_rate"])
        acc[k]["ri_eff"] += float(row["replay_effective_intercept"])
        acc[k]["mbps"] += float(row["recv_mbps"])
with open(avg, "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f)
    w.writerow(["scenario","algo","runs","success_rate_mean","replay_effective_intercept_mean","recv_mbps_mean"])
    for (scenario, algo), v in sorted(acc.items()):
        n = v["n"]
        w.writerow([scenario, algo, n, f"{v['success']/n:.6f}", f"{v['ri_eff']/n:.6f}", f"{v['mbps']/n:.3f}"])
PY

echo "[3/3] done"
echo "raw: ${RAW_CSV}"
echo "avg: ${AVG_CSV}"
column -s, -t "${AVG_CSV}" | sed -n '1,80p'
