# 编译器定义
CC = gcc

# --- 变量定义 ---
# 主程序名称
APP = l2fwd-plugin-host
# vmmu api demo
DEMO = vmmu-api-demo
# multi uav coordination demo
MSMP_DEMO = msmp-multi-uav-demo
# multi base-station handover demo
BS_HANDOVER_DEMO = multi-bs-handover-demo
# cloud direct vmmu control demo
CLOUD_DIRECT_DEMO = cloud-direct-vmmu-demo
# cloud edge memory controller demo (cloud-only controller)
CLOUD_EDGE_CTRL_DEMO = cloud-edge-memory-controller-demo
# cloud-edge mavlink simulation demo
CLOUD_EDGE_MAVSIM_DEMO = cloud-edge-mavsim-demo
# dpdk runtime server
DPDK_SERVER = runtime-dpdk-server
# srv6 tx generator
SRV6_TX_GEN = srv6-tx-gen
# runtime-ros2 bridge shared library
ROS2_BRIDGE_SO = libvmmu_ros2_bridge.so
# ros2 bridge minimal semantics test
ROS2_SEM_TEST = vmmu-ros2-semantics-test
# 插件名称
PLUGIN = libnv12_patcher.so

# 主程序的所有 .c 源文件对应的 .o 文件
APP_OBJS = build/main.o build/srv6.o build/flowscore_proto.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o build/fc10_spp.o
# 插件的源文件更新为 .c 文件
PLUGIN_OBJS = build/nv12_gray_patch.o
DEMO_OBJS = build/vmmu_api_demo.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
MSMP_DEMO_OBJS = build/msmp_multi_uav_demo.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
BS_HANDOVER_DEMO_OBJS = build/multi_bs_handover_demo.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
CLOUD_DIRECT_DEMO_OBJS = build/cloud_direct_vmmu_control_demo.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
CLOUD_EDGE_CTRL_DEMO_OBJS = build/cloud_edge_memory_controller.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
CLOUD_EDGE_MAVSIM_DEMO_OBJS = build/cloud_edge_mavsim_demo.o build/edge_runtime_bridge.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o
DPDK_SERVER_OBJS = build/runtime_dpdk_server.o build/runtime.o
SRV6_TX_GEN_OBJS = build/srv6_tx_gen.o
ROS2_BRIDGE_OBJS = build/vmmu_ros2_bridge.o build/runtime_pic.o build/runtime_client_pic.o build/runtime_client_dpdk_pic.o build/runtime_dpdk_transport_pic.o build/vmmu_api_pic.o
ROS2_SEM_TEST_OBJS = build/vmmu_ros2_semantics_test.o build/runtime.o build/runtime_client.o build/runtime_client_dpdk.o build/runtime_dpdk_transport.o build/vmmu_api.o build/vmmu_ros2_bridge.o

# DPDK 的编译和链接标志 (通过 pkg-config 获取)
DPDK_CFLAGS = $(shell pkg-config --cflags libdpdk)
DPDK_LDFLAGS = $(shell pkg-config --libs libdpdk)

# --- 编译标志 ---
# CFLAGS for DPDK (给 .c 和 .so 文件用)
CFLAGS += -O0 -g $(DPDK_CFLAGS)

# LDFLAGS for DPDK (主程序链接用)
# -ldl 是动态加载库 (dlopen) 所必需的
LDFLAGS += $(DPDK_LDFLAGS) -ldl

# --- 目标规则 ---

# 默认目标：编译所有东西
all: $(APP) $(PLUGIN)

$(DEMO): $(DEMO_OBJS)
	@echo "Linking demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(MSMP_DEMO): $(MSMP_DEMO_OBJS)
	@echo "Linking multi-uav demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(BS_HANDOVER_DEMO): $(BS_HANDOVER_DEMO_OBJS)
	@echo "Linking multi-bs handover demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(CLOUD_DIRECT_DEMO): $(CLOUD_DIRECT_DEMO_OBJS)
	@echo "Linking cloud direct demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(CLOUD_EDGE_CTRL_DEMO): $(CLOUD_EDGE_CTRL_DEMO_OBJS)
	@echo "Linking cloud edge controller demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(CLOUD_EDGE_MAVSIM_DEMO): $(CLOUD_EDGE_MAVSIM_DEMO_OBJS)
	@echo "Linking cloud-edge mavsim demo: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(DPDK_SERVER): $(DPDK_SERVER_OBJS)
	@echo "Linking dpdk server: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(SRV6_TX_GEN): $(SRV6_TX_GEN_OBJS)
	@echo "Linking srv6 tx generator: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

$(ROS2_BRIDGE_SO): $(ROS2_BRIDGE_OBJS)
	@echo "Linking ROS2 bridge shared library: $@"
	$(CC) -shared $^ -o $@ $(DPDK_LDFLAGS)

$(ROS2_SEM_TEST): $(ROS2_SEM_TEST_OBJS)
	@echo "Linking ROS2 semantics test: $@"
	$(CC) $^ -o $@ $(LDFLAGS) -lm

# --- 编译和链接插件 (.so) ---
# 链接插件：依赖于它的 .o 文件
$(PLUGIN): $(PLUGIN_OBJS)
	@echo "Linking plugin: $@"
	$(CC) -shared $^ -o $@

# 编译插件的 .o 文件
build/nv12_gray_patch.o: nv12_gray_patch.c nv12_gray_patch.h | build
	@echo "Compiling C Plugin: $<"
	# 为插件的 .o 文件编译添加 -fPIC 标志
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# --- 编译和链接主程序 (可执行文件) ---
# 链接主程序：依赖于它所有的 .o 文件
$(APP): $(APP_OBJS)
	@echo "Linking application: $@"
	$(CC) $^ -o $@ $(LDFLAGS)

# 编译主程序的 .o 文件
build/main.o: main.c nv12_gray_patch.h srv6.h flowscore_proto.h fc10_spp.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/srv6.o: srv6.c srv6.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/flowscore_proto.o: flowscore_proto.c flowscore_proto.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime.o: runtime.c runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime_client.o: runtime_client.c runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime_client_dpdk.o: runtime_client_dpdk.c runtime_client.h runtime_dpdk_transport.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime_dpdk_transport.o: runtime_dpdk_transport.c runtime_dpdk_transport.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/vmmu_api.o: vmmu_api.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/fc10_spp.o: fc10_spp.c fc10_spp.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/vmmu_api_demo.o: vmmu_api_demo.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/msmp_multi_uav_demo.o: msmp_multi_uav_demo.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/multi_bs_handover_demo.o: multi_bs_handover_demo.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/cloud_direct_vmmu_control_demo.o: cloud_direct_vmmu_control_demo.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/cloud_edge_memory_controller.o: cloud_edge_memory_controller.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/cloud_edge_mavsim_demo.o: cloud_edge_mavsim_demo.c edge_runtime_bridge.h vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/edge_runtime_bridge.o: edge_runtime_bridge.c edge_runtime_bridge.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime_dpdk_server.o: runtime_dpdk_server.c runtime.h runtime_dpdk_transport.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/srv6_tx_gen.o: srv6_tx_gen.c | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/vmmu_ros2_bridge.o: vmmu_ros2_bridge.c vmmu_ros2_bridge.h vmmu_api.h runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

build/vmmu_ros2_semantics_test.o: vmmu_ros2_semantics_test.c vmmu_ros2_bridge.h runtime.h | build
	@echo "Compiling C: $<"
	$(CC) $(CFLAGS) -c $< -o $@

build/runtime_pic.o: runtime.c runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

build/runtime_client_pic.o: runtime_client.c runtime_client.h runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

build/vmmu_api_pic.o: vmmu_api.c vmmu_api.h runtime_client.h runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

build/runtime_client_dpdk_pic.o: runtime_client_dpdk.c runtime_client.h runtime_dpdk_transport.h runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

build/runtime_dpdk_transport_pic.o: runtime_dpdk_transport.c runtime_dpdk_transport.h runtime.h | build
	@echo "Compiling C PIC: $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# --- 辅助规则 ---
# 创建 build 目录
build:
	@mkdir -p $@

# 清理生成的文件
clean:
	@echo "Cleaning project..."
	rm -f $(APP) $(DEMO) $(DPDK_SERVER) $(SRV6_TX_GEN) $(PLUGIN) build/*.o

# 防止文件名与规则名冲突
.PHONY: all clean build
