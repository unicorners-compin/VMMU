#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

ACTION="${1:-}"

CLOUD_CONTAINER="${CLOUD_CONTAINER:-vmmu-tx}"
EDGE_CONTAINER="${EDGE_CONTAINER:-vmmu-rx}"
BR_NAME="${BR_NAME:-vmmu-br0}"

DYN_REPO="${DYN_REPO:-/home/zyren/dynamic-UAV-topo}"
EDGE_APP_DIR="${EDGE_APP_DIR:-/home/zyren/dynamic-UAV-topo}"
EDGE_LIB_DIR="${EDGE_LIB_DIR:-/opt/vmmu}"
EDGE_LIB="${EDGE_LIB_DIR}/libvmmu_ros2_bridge.so"
HOST_ROS_DIR="${HOST_ROS_DIR:-/opt/ros}"
HOST_DYN_REPO="${HOST_DYN_REPO:-/home/zyren/dynamic-UAV-topo}"
HOST_LIBPYTHON="${HOST_LIBPYTHON:-/usr/lib/x86_64-linux-gnu/libpython3.10.so.1.0}"
HOST_USR_LIB64="${HOST_USR_LIB64:-/usr/lib/x86_64-linux-gnu}"
HOST_LIB64="${HOST_LIB64:-/lib/x86_64-linux-gnu}"
HOST_USR_LOCAL_LIB64="${HOST_USR_LOCAL_LIB64:-/usr/local/lib/x86_64-linux-gnu}"
HOST_PY_DIST="${HOST_PY_DIST:-/usr/lib/python3/dist-packages}"
HOST_ETC_ALTERNATIVES="${HOST_ETC_ALTERNATIVES:-/etc/alternatives}"

INSTANCE_COUNT="${INSTANCE_COUNT:-4}"
PUBLISH_HZ="${PUBLISH_HZ:-5}"
TOTAL_CORES="${TOTAL_CORES:-4}"
SWARM_COMMAND_TEMPLATE="${SWARM_COMMAND_TEMPLATE:-sleep 1000}"
BRIDGE_MODE="${BRIDGE_MODE:-dpdk_remote}"
VMMU_DPDK_PORT="${VMMU_DPDK_PORT:-0}"
VMMU_DPDK_RXQ="${VMMU_DPDK_RXQ:-0}"
VMMU_DPDK_TXQ="${VMMU_DPDK_TXQ:-0}"
VMMU_DPDK_ETHER_TYPE="${VMMU_DPDK_ETHER_TYPE:-0x88B5}"
VMMU_DPDK_DST_MAC="${VMMU_DPDK_DST_MAC:-}"
VMMU_DPDK_EAL_ARGS="${VMMU_DPDK_EAL_ARGS:-}"
EDGE_RUNTIME_IP="${EDGE_RUNTIME_IP:-127.0.0.1}"
EDGE_RUNTIME_PORT="${EDGE_RUNTIME_PORT:-39090}"
EDGE_RUNTIME_SESSION="${EDGE_RUNTIME_SESSION:-1}"
REMOTE_MAP_PATH="${REMOTE_MAP_PATH:-/home/zyren/VMMU/tmp/cloud_edge_map.csv}"

if [[ -n "${DOCKER:-}" ]]; then
  read -r -a DOCKER_CMD <<< "${DOCKER}"
elif sudo -n docker ps >/dev/null 2>&1; then
  DOCKER_CMD=(sudo -n docker)
else
  DOCKER_CMD=(docker)
fi

usage() {
  cat <<'EOF'
Usage:
  bash scripts/cloud_edge_ros2_runtime_stack.sh <action>

Actions:
  up-env      启动 cloud/edge docker + ovs 基础环境
  down-env    关闭 cloud/edge docker + ovs 基础环境
  prepare     在 edge 容器安装 ROS2 Humble 运行依赖（首次）
  deploy      下发 dynamic-UAV-topo 与 libvmmu_ros2_bridge.so 到 edge 容器并构建 ros2_ws
  start-edge  在 edge 容器启动 swarm_uav_manager + vmmu_runtime_bridge
  status      查看 edge 栈状态并抓取一次 /swarm/mission_targets_vmmu
  stop-edge   停止 edge 栈
EOF
}

need_action() {
  if [[ -z "${ACTION}" ]]; then
    usage
    exit 1
  fi
}

ensure_env() {
  if ! "${DOCKER_CMD[@]}" inspect "${CLOUD_CONTAINER}" >/dev/null 2>&1 || \
     ! "${DOCKER_CMD[@]}" inspect "${EDGE_CONTAINER}" >/dev/null 2>&1; then
    local tx_extra="-v ${HOST_ROS_DIR}:${HOST_ROS_DIR}:ro -v ${HOST_LIBPYTHON}:${HOST_LIBPYTHON}:ro -v ${HOST_USR_LIB64}:${HOST_USR_LIB64}:ro -v ${HOST_LIB64}:${HOST_LIB64}:ro -v ${HOST_USR_LOCAL_LIB64}:${HOST_USR_LOCAL_LIB64}:ro -v ${HOST_PY_DIST}:${HOST_PY_DIST}:ro -v ${HOST_ETC_ALTERNATIVES}:${HOST_ETC_ALTERNATIVES}:ro -v ${ROOT_DIR}:${ROOT_DIR}"
    local rx_extra="-v ${HOST_ROS_DIR}:${HOST_ROS_DIR}:ro -v ${HOST_LIBPYTHON}:${HOST_LIBPYTHON}:ro -v ${HOST_USR_LIB64}:${HOST_USR_LIB64}:ro -v ${HOST_LIB64}:${HOST_LIB64}:ro -v ${HOST_USR_LOCAL_LIB64}:${HOST_USR_LOCAL_LIB64}:ro -v ${HOST_PY_DIST}:${HOST_PY_DIST}:ro -v ${HOST_ETC_ALTERNATIVES}:${HOST_ETC_ALTERNATIVES}:ro -v ${HOST_DYN_REPO}:${EDGE_APP_DIR} -v ${ROOT_DIR}:${ROOT_DIR}"
    BR_NAME="${BR_NAME}" TX_CONTAINER="${CLOUD_CONTAINER}" RX_CONTAINER="${EDGE_CONTAINER}" \
      TX_EXTRA_DOCKER_ARGS="${tx_extra}" RX_EXTRA_DOCKER_ARGS="${rx_extra}" \
      bash scripts/up_vmmu_ovs_docker_env.sh
  fi
}

prepare_edge() {
  ensure_env
  if "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "test -f /opt/ros/humble/setup.bash"; then
    echo "[prepare] edge already has /opt/ros/humble/setup.bash"
    return 0
  fi
  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc '
    set -euo pipefail
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -y
    apt-get install -y curl gnupg2 lsb-release software-properties-common
    if [[ ! -f /etc/apt/sources.list.d/ros2.list ]]; then
      curl -sSL https://raw.githubusercontent.com/ros/rosdistro/master/ros.key \
        -o /usr/share/keyrings/ros-archive-keyring.gpg
      echo "deb [arch=$(dpkg --print-architecture) signed-by=/usr/share/keyrings/ros-archive-keyring.gpg] http://packages.ros.org/ros2/ubuntu $(. /etc/os-release && echo $UBUNTU_CODENAME) main" \
        > /etc/apt/sources.list.d/ros2.list
    fi
    apt-get update -y
    apt-get install -y \
      ros-humble-ros-base \
      python3-colcon-common-extensions \
      python3-rosdep2 \
      python3-vcstool \
      python3-pip
  '
  echo "[prepare] edge ros2 runtime dependencies ready: ${EDGE_CONTAINER}"
}

deploy_edge() {
  ensure_env
  if [[ ! -d "${DYN_REPO}/.git" ]]; then
    echo "missing dynamic-UAV-topo repo: ${DYN_REPO}" >&2
    exit 2
  fi

  make -C flowcore_l2fwd_optimize_v3 libvmmu_ros2_bridge.so -j4

  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "mkdir -p '${EDGE_LIB_DIR}' '${EDGE_APP_DIR}'"
  "${DOCKER_CMD[@]}" cp "flowcore_l2fwd_optimize_v3/libvmmu_ros2_bridge.so" "${EDGE_CONTAINER}:${EDGE_LIB}"
  # Prefer bind-mounted repo; fallback to minimal file sync when mount is absent.
  if ! "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "test -f '${EDGE_APP_DIR}/scripts/vmmu_runtime_bridge.py'"; then
    "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc \
      "mkdir -p '${EDGE_APP_DIR}/scripts' '${EDGE_APP_DIR}/ros2_ws/src'"
    "${DOCKER_CMD[@]}" cp "${DYN_REPO}/scripts/vmmu_runtime_bridge.py" \
      "${EDGE_CONTAINER}:${EDGE_APP_DIR}/scripts/vmmu_runtime_bridge.py"
    "${DOCKER_CMD[@]}" cp "${DYN_REPO}/ros2_ws/src/." \
      "${EDGE_CONTAINER}:${EDGE_APP_DIR}/ros2_ws/src"
  fi

  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "
    set -euo pipefail
    if [[ -f '${EDGE_APP_DIR}/ros2_ws/install/setup.bash' ]]; then
      exit 0
    fi
    set +u
    source /opt/ros/humble/setup.bash
    set -u
    if ! command -v colcon >/dev/null 2>&1; then
      echo 'colcon missing in edge container and ros2_ws/install absent' >&2
      exit 3
    fi
    cd '${EDGE_APP_DIR}/ros2_ws'
    colcon build --symlink-install
  "
  echo "[deploy] edge app+bridge deployed: ${EDGE_CONTAINER}"
}

start_edge() {
  ensure_env
  stop_edge >/dev/null 2>&1 || true
  if [[ "${BRIDGE_MODE}" != "local" && "${BRIDGE_MODE}" != "dpdk_remote" ]]; then
    echo "[start-edge] FAIL: unsupported BRIDGE_MODE=${BRIDGE_MODE}, expect local|dpdk_remote" >&2
    return 11
  fi
  if [[ "${BRIDGE_MODE}" == "dpdk_remote" && -z "${VMMU_DPDK_DST_MAC}" ]]; then
    echo "[start-edge] FAIL: BRIDGE_MODE=dpdk_remote requires VMMU_DPDK_DST_MAC" >&2
    return 12
  fi
  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "
    set -euo pipefail
    cd '${EDGE_APP_DIR}'
    set +u
    export LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-}
    export PYTHONPATH=/usr/lib/python3/dist-packages:\${PYTHONPATH:-}
    export VMMU_DPDK_PORT='${VMMU_DPDK_PORT}'
    export VMMU_DPDK_RXQ='${VMMU_DPDK_RXQ}'
    export VMMU_DPDK_TXQ='${VMMU_DPDK_TXQ}'
    export VMMU_DPDK_ETHER_TYPE='${VMMU_DPDK_ETHER_TYPE}'
    export VMMU_DPDK_DST_MAC='${VMMU_DPDK_DST_MAC}'
    export VMMU_DPDK_EAL_ARGS='${VMMU_DPDK_EAL_ARGS}'
    source /opt/ros/humble/setup.bash
    source '${EDGE_APP_DIR}/ros2_ws/install/setup.bash'
    set -u
    nohup ros2 run swarm_uav_manager swarm_uav_manager_node --ros-args \
      -p instance_count:='${INSTANCE_COUNT}' \
      -p total_cores:='${TOTAL_CORES}' \
      -p publish_hz:='${PUBLISH_HZ}' \
      -p healthcheck_hz:=1 \
      -p output_topic:=/swarm/state_raw \
      -p mission_follow_enabled:=true \
      -p mission_topic:=/swarm/mission_targets_vmmu \
      -p command_template:='${SWARM_COMMAND_TEMPLATE}' >/tmp/swarm_manager_vmmu_runtime.log 2>&1 &
    nohup python3 '${EDGE_APP_DIR}/scripts/vmmu_runtime_bridge.py' --ros-args \
      -p input_topic:=/swarm/state_raw \
      -p output_topic:=/swarm/mission_targets_vmmu \
      -p bridge_mode:='${BRIDGE_MODE}' \
      -p edge_runtime_ip:='${EDGE_RUNTIME_IP}' \
      -p edge_runtime_port:='${EDGE_RUNTIME_PORT}' \
      -p edge_runtime_session:='${EDGE_RUNTIME_SESSION}' \
      -p remote_map:='${REMOTE_MAP_PATH}' \
      -p bridge_lib:='${EDGE_LIB}' >/tmp/vmmu_runtime_bridge.log 2>&1 &
  "
  echo "[start-edge] started on ${EDGE_CONTAINER}"
}

status_edge() {
  ensure_env
  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "
    set -euo pipefail
    ps -ef | grep -E 'swarm_uav_manager_node|vmmu_runtime_bridge.py' | grep -v grep || true
    echo '---- bridge log ----'
    if [[ -f /tmp/vmmu_runtime_bridge.log ]]; then
      tail -n 20 /tmp/vmmu_runtime_bridge.log
    else
      echo 'missing /tmp/vmmu_runtime_bridge.log'
    fi
    echo '---- manager log ----'
    if [[ -f /tmp/swarm_manager_vmmu_runtime.log ]]; then
      tail -n 20 /tmp/swarm_manager_vmmu_runtime.log
    else
      echo 'missing /tmp/swarm_manager_vmmu_runtime.log'
    fi
    if [[ -f /opt/ros/humble/setup.bash && -f '${EDGE_APP_DIR}/ros2_ws/install/setup.bash' ]]; then
      set +u
      export LD_LIBRARY_PATH=/usr/local/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:\${LD_LIBRARY_PATH:-}
      export PYTHONPATH=/usr/lib/python3/dist-packages:\${PYTHONPATH:-}
      source /opt/ros/humble/setup.bash
      source '${EDGE_APP_DIR}/ros2_ws/install/setup.bash'
      set -u
      timeout -s INT 8s ros2 topic echo /swarm/mission_targets_vmmu --once || true
    else
      echo 'ROS2 runtime not ready in edge container, run: prepare -> deploy -> start-edge'
    fi
  "
}

stop_edge() {
  ensure_env
  "${DOCKER_CMD[@]}" exec "${EDGE_CONTAINER}" bash -lc "
    pkill -f '[v]mmu_runtime_bridge.py' >/dev/null 2>&1 || true
    pkill -f '[s]warm_uav_manager_node' >/dev/null 2>&1 || true
  "
  echo "[stop-edge] stopped on ${EDGE_CONTAINER}"
}

need_action
case "${ACTION}" in
  up-env)
    TX_EXTRA_ARGS="-v ${HOST_ROS_DIR}:${HOST_ROS_DIR}:ro -v ${HOST_LIBPYTHON}:${HOST_LIBPYTHON}:ro -v ${HOST_USR_LIB64}:${HOST_USR_LIB64}:ro -v ${HOST_LIB64}:${HOST_LIB64}:ro -v ${HOST_USR_LOCAL_LIB64}:${HOST_USR_LOCAL_LIB64}:ro -v ${HOST_PY_DIST}:${HOST_PY_DIST}:ro -v ${HOST_ETC_ALTERNATIVES}:${HOST_ETC_ALTERNATIVES}:ro -v ${ROOT_DIR}:${ROOT_DIR}"
    RX_EXTRA_ARGS="-v ${HOST_ROS_DIR}:${HOST_ROS_DIR}:ro -v ${HOST_LIBPYTHON}:${HOST_LIBPYTHON}:ro -v ${HOST_USR_LIB64}:${HOST_USR_LIB64}:ro -v ${HOST_LIB64}:${HOST_LIB64}:ro -v ${HOST_USR_LOCAL_LIB64}:${HOST_USR_LOCAL_LIB64}:ro -v ${HOST_PY_DIST}:${HOST_PY_DIST}:ro -v ${HOST_ETC_ALTERNATIVES}:${HOST_ETC_ALTERNATIVES}:ro -v ${HOST_DYN_REPO}:${EDGE_APP_DIR} -v ${ROOT_DIR}:${ROOT_DIR}"
    BR_NAME="${BR_NAME}" TX_CONTAINER="${CLOUD_CONTAINER}" RX_CONTAINER="${EDGE_CONTAINER}" \
      bash scripts/down_vmmu_ovs_docker_env.sh || true
    BR_NAME="${BR_NAME}" TX_CONTAINER="${CLOUD_CONTAINER}" RX_CONTAINER="${EDGE_CONTAINER}" \
      TX_EXTRA_DOCKER_ARGS="${TX_EXTRA_ARGS}" RX_EXTRA_DOCKER_ARGS="${RX_EXTRA_ARGS}" \
      bash scripts/up_vmmu_ovs_docker_env.sh
    ;;
  down-env)
    BR_NAME="${BR_NAME}" TX_CONTAINER="${CLOUD_CONTAINER}" RX_CONTAINER="${EDGE_CONTAINER}" \
      bash scripts/down_vmmu_ovs_docker_env.sh
    ;;
  prepare)
    prepare_edge
    ;;
  deploy)
    deploy_edge
    ;;
  start-edge)
    start_edge
    ;;
  status)
    status_edge
    ;;
  stop-edge)
    stop_edge
    ;;
  *)
    usage
    exit 1
    ;;
esac
