#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

CLOUD_CONTAINER="${CLOUD_CONTAINER:-vmmu-tx}"
EDGE_RUNTIME_CONTAINER="${EDGE_RUNTIME_CONTAINER:-vmmu-rx}"
EDGE_BRIDGE_CONTAINER="${EDGE_BRIDGE_CONTAINER:-vmmu-edge-bridge}"
BR_NAME="${BR_NAME:-vmmu-br0}"
EDGE_BRIDGE_IP_CIDR="${EDGE_BRIDGE_IP_CIDR:-10.77.0.12/24}"
EDGE_BRIDGE_IP="${EDGE_BRIDGE_IP_CIDR%/*}"
EDGE_IP="${EDGE_IP:-10.77.0.11}"
UAVS="${UAVS:-4}"
POLICY_LOOPS="${POLICY_LOOPS:-200}"
POLICY_INTERVAL_MS="${POLICY_INTERVAL_MS:-100}"
MAP_PATH="${MAP_PATH:-/home/zyren/VMMU/tmp/cloud_edge_map.csv}"
BRIDGE_MAP_PATH="${BRIDGE_MAP_PATH:-/home/zyren/VMMU/tmp/cloud_edge_map_bridge.csv}"
SESSION_ID="${SESSION_ID:-$(( ( ( $(date +%s) + RANDOM + RANDOM ) % 64535 ) + 1000 ))}"
BRIDGE_SESSION_OFFSET="${BRIDGE_SESSION_OFFSET:-20000}"
DPDK_PORT="${DPDK_PORT:-0}"
DPDK_RXQ="${DPDK_RXQ:-0}"
DPDK_TXQ="${DPDK_TXQ:-0}"
RUNTIME_DPDK_EAL_ARGS="${RUNTIME_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=runtime}"
BRIDGE_DPDK_EAL_ARGS="${BRIDGE_DPDK_EAL_ARGS:---vdev=net_af_packet1,iface=eth1 --no-pci --file-prefix=bridge}"
CLOUD_DPDK_EAL_ARGS="${CLOUD_DPDK_EAL_ARGS:---vdev=net_af_packet0,iface=eth1 --no-pci --file-prefix=cloud}"
BENCH_LCORE="${BENCH_LCORE:-1}"
STABILITY_DURATION_SEC="${STABILITY_DURATION_SEC:-0}"
STABILITY_CHECK_INTERVAL_SEC="${STABILITY_CHECK_INTERVAL_SEC:-30}"
SWARM_COMMAND_TEMPLATE="${SWARM_COMMAND_TEMPLATE:-sleep 1000}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

cleanup() {
  "${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "pkill -x runtime-dpdk-se >/dev/null 2>&1 || true" || true
  "${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "pkill -x cloud_vmmu_policy_daemon >/dev/null 2>&1 || true" || true
  "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "pkill -f '[v]mmu_runtime_bridge.py' >/dev/null 2>&1 || true; pkill -f '[s]warm_uav_manager_node' >/dev/null 2>&1 || true" || true
  sudo -n /usr/local/bin/ovs-docker del-port "${BR_NAME}" eth1 "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
  "${DOCKER_CMD[@]}" rm -f "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
}
trap cleanup EXIT

require_proc() {
  local c="$1"
  local p="$2"
  local name="$3"
  if ! "${DOCKER_CMD[@]}" exec "${c}" bash -lc "pgrep -f '${p}' >/dev/null 2>&1"; then
    echo "[closed-loop] FAIL: ${name} not running (container=${c} proc=${p})" >&2
    return 1
  fi
  return 0
}

dump_fail_logs() {
  echo "---- edge runtime dpdk log ----" >&2
  "${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "tail -n 120 /tmp/runtime_dpdk_server.log" >&2 || true
  echo "---- edge bridge log ----" >&2
  "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "tail -n 120 /tmp/vmmu_runtime_bridge.log" >&2 || true
  echo "---- cloud policy log ----" >&2
  "${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "tail -n 120 /tmp/cloud_vmmu_policy_daemon.log" >&2 || true
}

mkdir -p "$(dirname "${MAP_PATH}")"

echo "[closed-loop] up env"
bash scripts/cloud_edge_ros2_runtime_stack.sh up-env >/dev/null

echo "[closed-loop] create edge bridge container"
"${DOCKER_CMD[@]}" rm -f "${EDGE_BRIDGE_CONTAINER}" >/dev/null 2>&1 || true
"${DOCKER_CMD[@]}" run -d --name "${EDGE_BRIDGE_CONTAINER}" --hostname "${EDGE_BRIDGE_CONTAINER}" \
  --network none --privileged \
  -v /dev/hugepages:/dev/hugepages \
  -v /home/zyren/VMMU/flowcore_l2fwd_optimize_v3:/flowcore_l2fwd_optimize_v3 \
  -v /opt/ros:/opt/ros:ro \
  -v /usr/lib/x86_64-linux-gnu/libpython3.10.so.1.0:/usr/lib/x86_64-linux-gnu/libpython3.10.so.1.0:ro \
  -v /usr/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:ro \
  -v /lib/x86_64-linux-gnu:/lib/x86_64-linux-gnu:ro \
  -v /usr/local/lib/x86_64-linux-gnu:/usr/local/lib/x86_64-linux-gnu:ro \
  -v /usr/lib/python3/dist-packages:/usr/lib/python3/dist-packages:ro \
  -v /etc/alternatives:/etc/alternatives:ro \
  -v /home/zyren/dynamic-UAV-topo:/home/zyren/dynamic-UAV-topo \
  -v /home/zyren/VMMU:/home/zyren/VMMU \
  docker-an-node5:latest sleep infinity >/dev/null
sudo -n /usr/local/bin/ovs-docker add-port "${BR_NAME}" eth1 "${EDGE_BRIDGE_CONTAINER}" --ipaddress="${EDGE_BRIDGE_IP_CIDR}" >/dev/null

echo "[closed-loop] build and deploy edge ros2 bridge stack to bridge container"
EDGE_CONTAINER="${EDGE_BRIDGE_CONTAINER}" bash scripts/cloud_edge_ros2_runtime_stack.sh deploy >/dev/null

echo "[closed-loop] detect cloud/edge mac"
EDGE_MAC="$("${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
BRIDGE_MAC="$("${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
CLOUD_MAC="$("${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "tr '[:upper:]' '[:lower:]' </sys/class/net/eth1/address | tr -d '\r\n'")"
if [[ -z "${EDGE_MAC}" || -z "${CLOUD_MAC}" || -z "${BRIDGE_MAC}" ]]; then
  echo "[closed-loop] FAIL: cannot detect runtime/bridge/cloud mac" >&2
  exit 11
fi
echo "[closed-loop] runtime_mac=${EDGE_MAC} bridge_mac=${BRIDGE_MAC} cloud_mac=${CLOUD_MAC}"
echo "[closed-loop] session_id=${SESSION_ID}"

echo "[closed-loop] compile host binaries"
gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_server.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/runtime_dpdk_server_host

gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/cloud_edge_region_bootstrap.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client_dpdk.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_transport.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/cloud_edge_region_bootstrap_host

gcc -O2 -I/home/zyren/VMMU/flowcore_l2fwd_optimize_v3 \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/cloud_vmmu_policy_daemon.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_client_dpdk.c \
  /home/zyren/VMMU/flowcore_l2fwd_optimize_v3/runtime_dpdk_transport.c \
  $(pkg-config --cflags --libs libdpdk) \
  -o /tmp/cloud_vmmu_policy_daemon_host

echo "[closed-loop] copy binaries to containers"
"${DOCKER_CMD[@]}" cp /tmp/runtime_dpdk_server_host "${EDGE_RUNTIME_CONTAINER}:/tmp/runtime-dpdk-server"
"${DOCKER_CMD[@]}" cp /tmp/cloud_edge_region_bootstrap_host "${CLOUD_CONTAINER}:/tmp/cloud_edge_region_bootstrap"
"${DOCKER_CMD[@]}" cp /tmp/cloud_vmmu_policy_daemon_host "${CLOUD_CONTAINER}:/tmp/cloud_vmmu_policy_daemon"

echo "[closed-loop] start edge runtime-dpdk-server"
"${DOCKER_CMD[@]}" exec "${EDGE_RUNTIME_CONTAINER}" bash -lc "
  set -euo pipefail
  pkill -x runtime-dpdk-se >/dev/null 2>&1 || true
  nohup env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${CLOUD_MAC} VMMU_DPDK_EAL_ARGS='${RUNTIME_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/runtime-dpdk-server >/tmp/runtime_dpdk_server.log 2>&1 &
"
sleep 1
require_proc "${EDGE_RUNTIME_CONTAINER}" "[r]untime-dpdk-se" "runtime-dpdk-server"

echo "[closed-loop] bootstrap map from cloud (dpdk)"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    CLOUD_EDGE_TRANSPORT=dpdk \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_edge_region_bootstrap ${EDGE_IP} 39090 ${UAVS} ${MAP_PATH} ${SESSION_ID}
" | tee /tmp/cloud_edge_region_bootstrap.log

if ! grep -q "RESULT: OK" /tmp/cloud_edge_region_bootstrap.log; then
  echo "[closed-loop] FAIL: bootstrap failed" >&2
  exit 1
fi

echo "[closed-loop] build bridge-only session map"
python3 - "$MAP_PATH" "$BRIDGE_MAP_PATH" "$BRIDGE_SESSION_OFFSET" <<'PY'
import csv
import sys
from pathlib import Path

src = Path(sys.argv[1])
dst = Path(sys.argv[2])
off = int(sys.argv[3])
if off <= 0:
    raise SystemExit("BRIDGE_SESSION_OFFSET must be > 0")

rows = []
with src.open("r", encoding="utf-8") as f:
    for line in f:
        if line.startswith("#") or not line.strip():
            rows.append(line)
            continue
        parts = line.strip().split(",")
        if len(parts) < 15:
            rows.append(line)
            continue
        s = int(parts[2])
        s2 = ((s + off - 1) % 65535) + 1
        parts[2] = str(s2)
        rows.append(",".join(parts) + "\n")

dst.parent.mkdir(parents=True, exist_ok=True)
with dst.open("w", encoding="utf-8") as f:
    for r in rows:
        f.write(r)
PY

echo "[closed-loop] start edge ros2 bridge in dpdk_remote mode"
BRIDGE_MODE=dpdk_remote VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS="${BRIDGE_DPDK_EAL_ARGS}" EDGE_RUNTIME_SESSION=$(( ((SESSION_ID + BRIDGE_SESSION_OFFSET - 1) % 65535) + 1 )) REMOTE_MAP_PATH=${BRIDGE_MAP_PATH} \
INSTANCE_COUNT=${UAVS} \
SWARM_COMMAND_TEMPLATE="${SWARM_COMMAND_TEMPLATE}" \
EDGE_CONTAINER="${EDGE_BRIDGE_CONTAINER}" bash scripts/cloud_edge_ros2_runtime_stack.sh start-edge >/dev/null
sleep 1
if ! "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "pgrep -f '[v]mmu_runtime_bridge.py' >/dev/null 2>&1"; then
  echo "[closed-loop] FAIL: edge bridge not running" >&2
  dump_fail_logs
  exit 12
fi
if [[ "${SWARM_COMMAND_TEMPLATE}" == *"px4_sitl_default/bin/px4"* ]]; then
  require_proc "${EDGE_BRIDGE_CONTAINER}" "px4_sitl_default/bin/px4" "px4 sitl"
fi

echo "[closed-loop] start cloud policy daemon (dpdk)"
"${DOCKER_CMD[@]}" exec "${CLOUD_CONTAINER}" bash -lc "
  set -euo pipefail
  pkill -x cloud_vmmu_policy_daemon >/dev/null 2>&1 || true
  nohup env LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-} \
    CLOUD_EDGE_TRANSPORT=dpdk \
    VMMU_DPDK_PORT=${DPDK_PORT} VMMU_DPDK_RXQ=${DPDK_RXQ} VMMU_DPDK_TXQ=${DPDK_TXQ} \
    VMMU_DPDK_DST_MAC=${EDGE_MAC} VMMU_DPDK_EAL_ARGS='${CLOUD_DPDK_EAL_ARGS}' BENCH_LCORE=${BENCH_LCORE} \
    /tmp/cloud_vmmu_policy_daemon ${EDGE_IP} 39090 ${MAP_PATH} ${POLICY_LOOPS} ${POLICY_INTERVAL_MS} >/tmp/cloud_vmmu_policy_daemon.log 2>&1 &
"
sleep 1
require_proc "${CLOUD_CONTAINER}" "[c]loud_vmmu_policy_daemon" "cloud policy daemon"

sleep 4

echo "[closed-loop] verify edge topic"
"${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "
  set -euo pipefail
  set +u
  export LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-}
  export PYTHONPATH=/usr/lib/python3/dist-packages:\${PYTHONPATH:-}
  source /opt/ros/humble/setup.bash
  source /home/zyren/dynamic-UAV-topo/ros2_ws/install/setup.bash
  set -u
  timeout -s INT 8s ros2 topic echo /swarm/mission_targets_vmmu --once
" | tee /tmp/cloud_edge_closed_loop_topic.log || true

if ! grep -q "uav_id:" /tmp/cloud_edge_closed_loop_topic.log; then
  echo "[closed-loop] FAIL: no mission topic output" >&2
  dump_fail_logs
  exit 2
fi

if [[ "${STABILITY_DURATION_SEC}" -gt 0 ]]; then
  echo "[closed-loop] stability soak start duration_sec=${STABILITY_DURATION_SEC} check_interval_sec=${STABILITY_CHECK_INTERVAL_SEC}"
  end_ts=$(( $(date +%s) + STABILITY_DURATION_SEC ))
  checks=0
  while [[ "$(date +%s)" -lt "${end_ts}" ]]; do
    require_proc "${EDGE_RUNTIME_CONTAINER}" "[r]untime-dpdk-se" "runtime-dpdk-server"
    require_proc "${EDGE_BRIDGE_CONTAINER}" "[v]mmu_runtime_bridge.py" "edge bridge"
    require_proc "${CLOUD_CONTAINER}" "[c]loud_vmmu_policy_daemon" "cloud policy daemon"
    if "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "
      set -euo pipefail
      set +u
      export LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-}
      export PYTHONPATH=/usr/lib/python3/dist-packages:\${PYTHONPATH:-}
      source /opt/ros/humble/setup.bash
      source /home/zyren/dynamic-UAV-topo/ros2_ws/install/setup.bash
      set -u
      timeout -s INT 8s ros2 topic echo /swarm/mission_targets_vmmu --once
    " >/tmp/cloud_edge_stability_topic_once.log 2>&1; then
      :
    else
      echo "[closed-loop] FAIL: stability topic check timeout" >&2
      dump_fail_logs
      exit 3
    fi
    if "${DOCKER_CMD[@]}" exec "${EDGE_BRIDGE_CONTAINER}" bash -lc "tail -n 200 /tmp/vmmu_runtime_bridge.log | grep -q 'ETIMEOUT_TRANSPORT'"; then
      echo "[closed-loop] FAIL: bridge timeout detected during stability soak" >&2
      dump_fail_logs
      exit 4
    fi
    checks=$((checks + 1))
    echo "[closed-loop] stability check=${checks} ok"
    sleep "${STABILITY_CHECK_INTERVAL_SEC}"
  done
  echo "[closed-loop] stability soak PASS checks=${checks}"
fi

echo "[closed-loop] PASS"
