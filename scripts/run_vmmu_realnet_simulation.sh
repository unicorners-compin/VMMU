#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

TX_CONTAINER="${TX_CONTAINER:-vmmu-tx}"
RX_CONTAINER="${RX_CONTAINER:-vmmu-rx}"
RX_IP="${RX_IP:-10.77.0.11}"
PROFILES="${PROFILES:-baseline,metro,wan,harsh}"
PAYLOAD="${PAYLOAD:-1048576}"
DURATION="${DURATION:-8}"
ACK_WINDOW="${ACK_WINDOW:-64}"
BASE_UDP_PORT="${BASE_UDP_PORT:-40400}"
BASE_TCP_PORT="${BASE_TCP_PORT:-40500}"
REPAIR_MAX_ROUNDS="${REPAIR_MAX_ROUNDS:-3}"
COMMIT_INTERVAL="${COMMIT_INTERVAL:-8}"
QUERY_INTERVAL="${QUERY_INTERVAL:-32}"
EPOCH_BYTES="${EPOCH_BYTES:-1048576}"
REPORT_DIR="${REPORT_DIR:-docs/dev/reports}"
BASELINE_BYTES="${BASELINE_BYTES:-67108864}"
BASELINE_CHUNK="${BASELINE_CHUNK:-1024}"
RUNS_PER_CASE="${RUNS_PER_CASE:-3}"
CASE_TIMEOUT_SEC="${CASE_TIMEOUT_SEC:-45}"
ENABLE_FASTPROTO="${ENABLE_FASTPROTO:-0}"
ENABLE_QUIC="${ENABLE_QUIC:-0}"
RUN_NONCE="${RUN_NONCE:-$(( (10#$(date +%S) * 17 + $$) % 1000 ))}"
BASELINE_PROFILE="${BASELINE_PROFILE:-paper_v1}"
TRANSPORT_BASELINE_AVAILABLE=1

apply_baseline_profile() {
  case "${BASELINE_PROFILE}" in
    paper_v1)
      PROFILES="baseline,metro,wan,harsh"
      PAYLOAD="262144"
      DURATION="2"
      ACK_WINDOW="16"
      REPAIR_MAX_ROUNDS="3"
      COMMIT_INTERVAL="8"
      QUERY_INTERVAL="32"
      EPOCH_BYTES="1048576"
      BASELINE_BYTES="67108864"
      BASELINE_CHUNK="1024"
      RUNS_PER_CASE="3"
      CASE_TIMEOUT_SEC="45"
      ENABLE_FASTPROTO="0"
      ENABLE_QUIC="0"
      ;;
    custom|none|"")
      ;;
    *)
      echo "unknown BASELINE_PROFILE=${BASELINE_PROFILE}" >&2
      exit 1
      ;;
  esac
}

row_health() {
  local rc="$1"
  local fail_rounds="$2"
  local replay_late_total="$3"
  local ok_runs="$4"
  local ok_num="${ok_runs%/*}"
  local ok_den="${ok_runs#*/}"
  if [[ "${rc}" != "0" || "${ok_num}" != "${ok_den}" ]]; then
    echo "FAIL"
    return
  fi
  if [[ "${fail_rounds}" != "0" || "${replay_late_total}" != "0" ]]; then
    echo "WARN"
    return
  fi
  echo "PASS"
}

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

apply_baseline_profile

mkdir -p "${REPORT_DIR}"
ts="$(date +%Y-%m-%d_%H%M%S)"
report="${REPORT_DIR}/${ts}-realnet-sim.md"

run_with_timeout() {
  local sec="$1"
  shift
  if command -v timeout >/dev/null 2>&1; then
    timeout --signal=TERM "${sec}" "$@"
  else
    "$@"
  fi
}

cleanup_residual() {
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    "pkill -x runtime_udp_server || true; pkill -x tcp_fast_rx || true; pkill -x udp_raw_rx || true; pkill -x fast_proto_rx || true; pkill -f quic_fast_rx.py || true" >/dev/null 2>&1 || true
  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    "pkill -x runtime_udp_bench || true; pkill -x tcp_fast_tx || true; pkill -x udp_raw_tx || true; pkill -x fast_proto_tx || true; pkill -f quic_fast_tx.py || true" >/dev/null 2>&1 || true
}

ensure_rte_config_header() {
  local host_hdr="flowcore_l2fwd_optimize_v3/rte_config.h"
  local host_build_hdr="flowcore_l2fwd_optimize_v3/rte_build_config.h"
  if [[ ! -f "${host_hdr}" ]]; then
    if [[ -f "/usr/local/include/rte_config.h" ]]; then
      cp /usr/local/include/rte_config.h "${host_hdr}"
    else
      echo "missing rte_config.h on host" >&2
      return 1
    fi
  fi
  if [[ ! -f "${host_build_hdr}" ]]; then
    if [[ -f "/usr/local/include/rte_build_config.h" ]]; then
      cp /usr/local/include/rte_build_config.h "${host_build_hdr}"
    else
      echo "missing rte_build_config.h on host" >&2
      return 1
    fi
  fi
  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc 'mkdir -p /usr/local/include'
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc 'mkdir -p /usr/local/include'
  "${DOCKER_CMD[@]}" cp "${host_hdr}" "${TX_CONTAINER}:/usr/local/include/rte_config.h"
  "${DOCKER_CMD[@]}" cp "${host_hdr}" "${RX_CONTAINER}:/usr/local/include/rte_config.h"
  "${DOCKER_CMD[@]}" cp "${host_build_hdr}" "${TX_CONTAINER}:/usr/local/include/rte_build_config.h"
  "${DOCKER_CMD[@]}" cp "${host_build_hdr}" "${RX_CONTAINER}:/usr/local/include/rte_build_config.h"
}

ensure_env() {
  if ! "${DOCKER_CMD[@]}" inspect "${TX_CONTAINER}" >/dev/null 2>&1 || \
     ! "${DOCKER_CMD[@]}" inspect "${RX_CONTAINER}" >/dev/null 2>&1; then
    bash scripts/up_vmmu_ovs_docker_env.sh
  fi
}

compile_once() {
  local bench_bin="/tmp/runtime_udp_bench.host"
  local server_bin="/tmp/runtime_udp_server.host"

  gcc -O3 -march=native -pthread \
    -Iflowcore_l2fwd_optimize_v3 \
    flowcore_l2fwd_optimize_v3/runtime_udp_bench.c \
    flowcore_l2fwd_optimize_v3/runtime_client.c \
    $(pkg-config --cflags --libs libdpdk) \
    -o "${bench_bin}"

  gcc -O3 -march=native \
    -Iflowcore_l2fwd_optimize_v3 \
    flowcore_l2fwd_optimize_v3/runtime_udp_server.c \
    flowcore_l2fwd_optimize_v3/runtime.c \
    $(pkg-config --cflags --libs libdpdk) \
    -o "${server_bin}"

  "${DOCKER_CMD[@]}" cp "${bench_bin}" "${TX_CONTAINER}:/tmp/runtime_udp_bench"
  "${DOCKER_CMD[@]}" cp "${server_bin}" "${RX_CONTAINER}:/tmp/runtime_udp_server"
  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc 'chmod +x /tmp/runtime_udp_bench'
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc 'chmod +x /tmp/runtime_udp_server'
}

compile_transport_once() {
  local required=(
    "flowcore_l2fwd_optimize_v3/fast_proto.h"
    "flowcore_l2fwd_optimize_v3/fast_proto_tx.c"
    "flowcore_l2fwd_optimize_v3/fast_proto_rx.c"
    "flowcore_l2fwd_optimize_v3/udp_raw_tx.c"
    "flowcore_l2fwd_optimize_v3/udp_raw_rx.c"
    "flowcore_l2fwd_optimize_v3/tcp_fast_tx.c"
    "flowcore_l2fwd_optimize_v3/tcp_fast_rx.c"
  )
  local f
  for f in "${required[@]}"; do
    if [[ ! -f "${f}" ]]; then
      echo "[transport-baseline] skip: missing ${f}"
      TRANSPORT_BASELINE_AVAILABLE=0
      return 0
    fi
  done

  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/fast_proto.h "${TX_CONTAINER}:/tmp/fast_proto.h"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/fast_proto.h "${RX_CONTAINER}:/tmp/fast_proto.h"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/fast_proto_tx.c "${TX_CONTAINER}:/tmp/fast_proto_tx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/fast_proto_rx.c "${RX_CONTAINER}:/tmp/fast_proto_rx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/udp_raw_tx.c "${TX_CONTAINER}:/tmp/udp_raw_tx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/udp_raw_rx.c "${RX_CONTAINER}:/tmp/udp_raw_rx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/tcp_fast_tx.c "${TX_CONTAINER}:/tmp/tcp_fast_tx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/tcp_fast_rx.c "${RX_CONTAINER}:/tmp/tcp_fast_rx.c"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/quic_fast_tx.py "${TX_CONTAINER}:/tmp/quic_fast_tx.py"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/quic_fast_rx.py "${RX_CONTAINER}:/tmp/quic_fast_rx.py"
  "${DOCKER_CMD[@]}" cp flowcore_l2fwd_optimize_v3/quic_gen_cert.py "${RX_CONTAINER}:/tmp/quic_gen_cert.py"

  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    'cd /tmp && gcc -O3 -march=native fast_proto_tx.c $(pkg-config --cflags --libs libdpdk) -o fast_proto_tx && gcc -O3 udp_raw_tx.c -o udp_raw_tx && gcc -O3 tcp_fast_tx.c -o tcp_fast_tx'
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    'cd /tmp && gcc -O3 -march=native fast_proto_rx.c -o fast_proto_rx && gcc -O3 udp_raw_rx.c -o udp_raw_rx && gcc -O3 tcp_fast_rx.c -o tcp_fast_rx'

  "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    'python3 -m pip install --user -q aioquic >/dev/null 2>&1 || true'
  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    'python3 -m pip install --user -q aioquic >/dev/null 2>&1 || true'

  if "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc "python3 -c 'import aioquic' >/dev/null 2>&1"; then
    "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
      'python3 /tmp/quic_gen_cert.py'
    "${DOCKER_CMD[@]}" cp "${RX_CONTAINER}:/tmp/quic_cert.pem" /tmp/vmmu_quic_cert.pem
    "${DOCKER_CMD[@]}" cp /tmp/vmmu_quic_cert.pem "${TX_CONTAINER}:/tmp/quic_cert.pem"
  fi
}

extract_metric() {
  local pattern="$1"
  local file="$2"
  grep -E "${pattern}" "${file}" | tail -1 || true
}

run_case() {
  local profile="$1"
  local mode="$2"
  local idx="$3"
  local udp_port=$((BASE_UDP_PORT + RUN_NONCE * 10 + idx))
  local tcp_port=$((BASE_TCP_PORT + RUN_NONCE * 10 + idx))
  local slog="/tmp/vmmu_server_${profile}_${mode}_${udp_port}.log"
  local log="/tmp/vmmu_bench_${profile}_${mode}_${udp_port}.log"
  local cmd=""
  local sum_thr=0
  local sum_retry=0
  local sum_soft=0
  local sum_repair=0
  local sum_fail=0
  local sum_replay_total=0
  local sum_replay_late_total=0
  local sum_replay_write=0
  local sum_replay_late_write=0
  local sum_replay_free=0
  local sum_replay_max_sid=0
  local sum_replay_max_count=0
  local ok_runs=0
  local fail_reason="ok"

  PROFILE="${profile}" TX_CONTAINER="${TX_CONTAINER}" RX_CONTAINER="${RX_CONTAINER}" \
    bash scripts/apply_vmmu_netem_profile.sh >/dev/null

  for r in $(seq 1 "${RUNS_PER_CASE}"); do
    cleanup_residual
    "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
      "pkill -x runtime_udp_server || true; nohup env BENCH_LCORE=1 stdbuf -oL -eL /tmp/runtime_udp_server 0.0.0.0 ${udp_port} ${tcp_port} >${slog}.${r} 2>&1 &"
    sleep 1

    case "${mode}" in
      reliable)
        cmd="FC_SINGLE_ALLOC=1 /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 1 ${ACK_WINDOW} ${DURATION}"
        ;;
      hybrid_no_repair)
        cmd="FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_CTRL_TCP=1 FC_CTRL_TCP_PORT=${tcp_port} FC_COMMIT_INTERVAL=${COMMIT_INTERVAL} FC_QUERY_INTERVAL=${QUERY_INTERVAL} FC_EPOCH_BYTES=${EPOCH_BYTES} /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 1 ${ACK_WINDOW} ${DURATION}"
        ;;
      hybrid_repair)
        cmd="FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_CTRL_TCP=1 FC_CTRL_TCP_PORT=${tcp_port} FC_COMMIT_INTERVAL=${COMMIT_INTERVAL} FC_QUERY_INTERVAL=${QUERY_INTERVAL} FC_EPOCH_BYTES=${EPOCH_BYTES} FC_CTRL_REPAIR=1 FC_CTRL_REPAIR_MAX_ROUNDS=${REPAIR_MAX_ROUNDS} /tmp/runtime_udp_bench ${RX_IP} ${udp_port} ${PAYLOAD} 1 ${ACK_WINDOW} ${DURATION}"
        ;;
      *)
        echo "unknown mode=${mode}" >&2
        exit 1
        ;;
    esac

    set +e
    run_with_timeout "${CASE_TIMEOUT_SEC}" "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc "${cmd}; echo RC=\$?" | tee "${log}.${r}" >/dev/null
    local run_rc=$?
    set -e
    "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc "cat ${slog}.${r} 2>/dev/null" > "${slog}.${r}" || true
    if [[ "${run_rc}" -ne 0 ]]; then
      fail_reason="timeout_or_exec_error"
      continue
    fi

    local rc thr retry soft repair fail
    local replay_total replay_late_total replay_write replay_late_write replay_free replay_max_sid replay_max_count
    rc="$(extract_metric '^RC=' "${log}.${r}" | cut -d= -f2)"
    thr="$(extract_metric '^payload throughput:' "${log}.${r}" | sed -E 's/^payload throughput: ([0-9.]+) Gbps.*/\1/')"
    retry="$(extract_metric '^runtime stats:' "${log}.${r}" | sed -E 's/.*retry=([0-9]+).*/\1/')"
    soft="$(extract_metric '^commit/query soft-fail rounds:' "${log}.${r}" | awk '{print $4}' || true)"
    repair="$(extract_metric '^repair chunks:' "${log}.${r}" | awk '{print $3}' || true)"
    fail="$(extract_metric '^repair rounds:' "${log}.${r}" | awk '{print $5}' || true)"
    replay_total="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*replay_total=([0-9]+).*/\1/' || true)"
    replay_late_total="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*replay_late_total=([0-9]+).*/\1/' || true)"
    replay_write="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*replay_write=([0-9]+).*/\1/' || true)"
    replay_late_write="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*replay_late_write=([0-9]+).*/\1/' || true)"
    replay_free="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*replay_free=([0-9]+).*/\1/' || true)"
    replay_max_sid="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*max_replay_sid=([0-9]+).*/\1/' || true)"
    replay_max_count="$(extract_metric '^runtime replay stats:' "${slog}.${r}" | sed -E 's/.*max_replay_count=([0-9]+).*/\1/' || true)"
    if [[ "${rc:-1}" != "0" ]]; then
      fail_reason="runtime_rc_${rc:-1}"
      continue
    fi
    sum_thr=$(awk -v a="${sum_thr}" -v b="${thr:-0}" 'BEGIN{printf "%.9f", a+b}')
    sum_retry=$((sum_retry + ${retry:-0}))
    sum_soft=$((sum_soft + ${soft:-0}))
    sum_repair=$((sum_repair + ${repair:-0}))
    sum_fail=$((sum_fail + ${fail:-0}))
    sum_replay_total=$((sum_replay_total + ${replay_total:-0}))
    sum_replay_late_total=$((sum_replay_late_total + ${replay_late_total:-0}))
    sum_replay_write=$((sum_replay_write + ${replay_write:-0}))
    sum_replay_late_write=$((sum_replay_late_write + ${replay_late_write:-0}))
    sum_replay_free=$((sum_replay_free + ${replay_free:-0}))
    sum_replay_max_sid=$((sum_replay_max_sid + ${replay_max_sid:-0}))
    sum_replay_max_count=$((sum_replay_max_count + ${replay_max_count:-0}))
    ok_runs=$((ok_runs + 1))
  done

  if [[ "${ok_runs}" -eq 0 ]]; then
    echo "${profile}|${mode}|1|0|0|0|0|0|0|0|0|0|0|0|0/${RUNS_PER_CASE}|${fail_reason}"
    return 0
  fi
  local avg_thr avg_retry avg_soft avg_repair avg_fail
  local avg_replay_total avg_replay_late_total avg_replay_write avg_replay_late_write avg_replay_free avg_replay_max_sid avg_replay_max_count
  avg_thr=$(awk -v s="${sum_thr}" -v n="${ok_runs}" 'BEGIN{printf "%.3f", s/n}')
  avg_retry=$((sum_retry / ok_runs))
  avg_soft=$((sum_soft / ok_runs))
  avg_repair=$((sum_repair / ok_runs))
  avg_fail=$((sum_fail / ok_runs))
  avg_replay_total=$((sum_replay_total / ok_runs))
  avg_replay_late_total=$((sum_replay_late_total / ok_runs))
  avg_replay_write=$((sum_replay_write / ok_runs))
  avg_replay_late_write=$((sum_replay_late_write / ok_runs))
  avg_replay_free=$((sum_replay_free / ok_runs))
  avg_replay_max_sid=$((sum_replay_max_sid / ok_runs))
  avg_replay_max_count=$((sum_replay_max_count / ok_runs))
  echo "${profile}|${mode}|0|${avg_thr}|${avg_retry}|${avg_soft}|${avg_repair}|${avg_fail}|${avg_replay_total}|${avg_replay_late_total}|${avg_replay_write}|${avg_replay_late_write}|${avg_replay_free}|${avg_replay_max_sid}|${avg_replay_max_count}|${ok_runs}/${RUNS_PER_CASE}|${fail_reason}"
}

run_transport_compare() {
  local profile="$1"
  local idx="$2"
  local tcp_port=$((BASE_TCP_PORT + 1000 + RUN_NONCE * 10 + idx))
  local udp_port=$((BASE_UDP_PORT + 1000 + RUN_NONCE * 10 + idx))
  local quic_port=$((BASE_UDP_PORT + 2000 + RUN_NONCE * 10 + idx))
  local tcp_log="/tmp/vmmu_tcp_${profile}_${tcp_port}.log"
  local udp_log="/tmp/vmmu_udp_fastproto_${profile}_${udp_port}.log"
  local udp_raw_log="/tmp/vmmu_udp_raw_${profile}_${udp_port}.log"
  local quic_log="/tmp/vmmu_quic_${profile}_${quic_port}.log"
  local tcp_gbps="NA"
  local udp_fastproto_gbps="NA"
  local udp_raw_gbps="NA"
  local quic_gbps="NA"
  if [[ "${TRANSPORT_BASELINE_AVAILABLE}" != "1" ]]; then
    echo "${profile}|N/A(skipped)|N/A(skipped)|N/A(skipped)|N/A(skipped)"
    return 0
  fi
  cleanup_residual

  PROFILE="${profile}" TX_CONTAINER="${TX_CONTAINER}" RX_CONTAINER="${RX_CONTAINER}" \
    bash scripts/apply_vmmu_netem_profile.sh >/dev/null

  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    "pkill -x tcp_fast_rx || true; nohup /tmp/tcp_fast_rx 0.0.0.0 ${tcp_port} >/tmp/tcp_fast_rx_${tcp_port}.log 2>&1 &"
  sleep 1
  run_with_timeout "${CASE_TIMEOUT_SEC}" "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    "/tmp/tcp_fast_tx ${RX_IP} ${tcp_port} ${BASELINE_BYTES} ${BASELINE_CHUNK}" | tee "${tcp_log}" >/dev/null
  tcp_gbps="$(extract_metric 'throughput=' "${tcp_log}" | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/')"
  tcp_gbps="${tcp_gbps:-NA}"

  "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
    "pkill -x udp_raw_rx || true; nohup /tmp/udp_raw_rx 0.0.0.0 ${udp_port} >/tmp/udp_raw_rx_${udp_port}.log 2>&1 &"
  sleep 1
  run_with_timeout "${CASE_TIMEOUT_SEC}" "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
    "/tmp/udp_raw_tx ${RX_IP} ${udp_port} ${BASELINE_BYTES} ${BASELINE_CHUNK}" | tee "${udp_raw_log}" >/dev/null
  udp_raw_gbps="$(extract_metric 'throughput=' "${udp_raw_log}" | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/')"
  udp_raw_gbps="${udp_raw_gbps:-NA}"

  if [[ "${ENABLE_FASTPROTO}" == "1" ]]; then
    "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
      "pkill -x fast_proto_rx || true; nohup /tmp/fast_proto_rx 0.0.0.0 ${udp_port} >/tmp/fast_proto_rx_${udp_port}.log 2>&1 &"
    sleep 1
    run_with_timeout "${CASE_TIMEOUT_SEC}" "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
      "/tmp/fast_proto_tx ${RX_IP} ${udp_port} ${BASELINE_BYTES}" | tee "${udp_log}" >/dev/null
    udp_fastproto_gbps="$(extract_metric 'throughput=' "${udp_log}" | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/')"
    udp_fastproto_gbps="${udp_fastproto_gbps:-NA}"
  else
    udp_fastproto_gbps="N/A(skipped)"
  fi

  if [[ "${ENABLE_QUIC}" == "1" ]] && \
     "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc "python3 -c 'import aioquic' >/dev/null 2>&1" && \
     "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc "python3 -c 'import aioquic' >/dev/null 2>&1"; then
    local ok=0
    "${DOCKER_CMD[@]}" exec "${RX_CONTAINER}" bash -lc \
      "nohup python3 /tmp/quic_fast_rx.py 0.0.0.0 ${quic_port} /tmp/quic_cert.pem /tmp/quic_key.pem >/tmp/quic_fast_rx_${quic_port}.log 2>&1 &"
    sleep 1
    for _ in 1 2 3; do
      if run_with_timeout "${CASE_TIMEOUT_SEC}" "${DOCKER_CMD[@]}" exec "${TX_CONTAINER}" bash -lc \
        "python3 /tmp/quic_fast_tx.py ${RX_IP} ${quic_port} ${BASELINE_BYTES}" >"${quic_log}" 2>&1; then
        ok=1
        break
      fi
      sleep 1
    done
    if [[ "${ok}" -eq 1 ]]; then
      quic_gbps="$(extract_metric 'throughput=' "${quic_log}" | sed -E 's/.*throughput=([0-9.]+) Gbps.*/\1/')"
      quic_gbps="${quic_gbps:-NA}"
    else
      quic_gbps="N/A(connect-fail)"
    fi
  else
    quic_gbps="N/A(no-quic-binary)"
  fi

  echo "${profile}|${tcp_gbps}|${udp_raw_gbps}|${udp_fastproto_gbps}|${quic_gbps}"
}

echo "[1/4] ensure env"
ensure_env
echo "[2/4] compile bench binaries"
compile_once
echo "[2.5/4] compile transport baselines"
compile_transport_once

rows=()
transport_rows=()
idx=0
IFS=',' read -r -a profile_arr <<< "${PROFILES}"
echo "[3/4] run matrix"
for p in "${profile_arr[@]}"; do
  rows+=("$(run_case "${p}" reliable "${idx}")"); idx=$((idx + 1))
  rows+=("$(run_case "${p}" hybrid_no_repair "${idx}")"); idx=$((idx + 1))
  rows+=("$(run_case "${p}" hybrid_repair "${idx}")"); idx=$((idx + 1))
  transport_rows+=("$(run_transport_compare "${p}" "${idx}")"); idx=$((idx + 1))
done

echo "[4/4] write report"
{
  overall_health="PASS"
  fail_cases=0
  warn_cases=0
  echo "# 真实网络仿真矩阵报告（自动生成）"
  echo
  echo "- 日期: ${ts}"
  echo "- baseline_profile: ${BASELINE_PROFILE}"
  echo "- payload: ${PAYLOAD}"
  echo "- duration: ${DURATION}s"
  echo "- ack_window: ${ACK_WINDOW}"
  echo "- profiles: ${PROFILES}"
  echo "- baseline_bytes(tcp/udp/quic): ${BASELINE_BYTES}"
  echo "- baseline_chunk(tcp/udp_raw): ${BASELINE_CHUNK}"
  echo "- runs_per_case: ${RUNS_PER_CASE}"
  echo "- case_timeout_sec: ${CASE_TIMEOUT_SEC}"
  echo "- hybrid_commit_interval: ${COMMIT_INTERVAL}"
  echo "- hybrid_query_interval: ${QUERY_INTERVAL}"
  echo "- hybrid_epoch_bytes: ${EPOCH_BYTES}"
  echo "- enable_fastproto: ${ENABLE_FASTPROTO}"
  echo "- enable_quic: ${ENABLE_QUIC}"
  echo "- health_rule: PASS(rc=0 且 ok_runs满额 且 fail_rounds=0 且 replay_late_total=0); WARN(其余非失败); FAIL(rc!=0 或 ok_runs不满)"
  echo
  echo "| profile | mode | rc | throughput_gbps | retry | soft_fail_rounds | repair_chunks | fail_rounds | replay_total | replay_late_total | replay_write | replay_late_write | replay_free | replay_max_sid | replay_max_count | ok_runs | fail_reason | health |"
  echo "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|"
  for r in "${rows[@]}"; do
    IFS='|' read -r c_profile c_mode c_rc c_thr c_retry c_soft c_repair c_fail \
      c_replay_total c_replay_late_total c_replay_write c_replay_late_write c_replay_free \
      c_replay_max_sid c_replay_max_count c_ok_runs c_fail_reason <<< "${r}"
    row_h="$(row_health "${c_rc}" "${c_fail}" "${c_replay_late_total}" "${c_ok_runs}")"
    if [[ "${row_h}" == "FAIL" ]]; then
      fail_cases=$((fail_cases + 1))
    elif [[ "${row_h}" == "WARN" ]]; then
      warn_cases=$((warn_cases + 1))
    fi
    echo "| ${c_profile} | ${c_mode} | ${c_rc} | ${c_thr} | ${c_retry} | ${c_soft} | ${c_repair} | ${c_fail} | ${c_replay_total} | ${c_replay_late_total} | ${c_replay_write} | ${c_replay_late_write} | ${c_replay_free} | ${c_replay_max_sid} | ${c_replay_max_count} | ${c_ok_runs} | ${c_fail_reason} | ${row_h} |"
  done
  if [[ "${fail_cases}" -gt 0 ]]; then
    overall_health="FAIL"
  elif [[ "${warn_cases}" -gt 0 ]]; then
    overall_health="WARN"
  fi
  echo
  echo "## 语义健康结论"
  echo
  echo "- overall_health: ${overall_health}"
  echo "- fail_cases: ${fail_cases}"
  echo "- warn_cases: ${warn_cases}"
  echo
  echo "## 传输层对照（同 netem profile）"
  echo
  echo "| profile | tcp_gbps | udp_raw_gbps | udp_reliable_fastproto_gbps | quic_gbps |"
  echo "|---|---:|---:|---:|---:|"
  for r in "${transport_rows[@]}"; do
    echo "| ${r//|/ | } |"
  done
} > "${report}"

echo "report=${report}"
