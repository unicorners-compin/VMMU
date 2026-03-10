SHELL := /bin/bash

.PHONY: vmmu-regression vmmu-up vmmu-down dpdk-3proto-test ebpf-xdp-enable ebpf-xdp-verify ebpf-xdp-disable node2-afxdp-enable node2-afxdp-verify node2-afxdp-disable node2-sppv2-2x2-test node2-sppv2-image-e2e-test node2-sppv2-mode-bench app-anti-reorder-replay-bench spp-vs-baselines-min-bench cloud-vs-spp-image-task api-contract-v1-gate multi-uav-demo cloud-direct-vmmu-demo cloud-edge-mavsim-demo cloud-edge-controller-demo

vmmu-regression:
	@bash scripts/vmmu_regression_gate.sh

vmmu-up:
	@bash scripts/up_vmmu_ovs_docker_env.sh

vmmu-down:
	@bash scripts/down_vmmu_ovs_docker_env.sh

dpdk-3proto-test:
	@bash scripts/test_dpdk_carriers_3proto.sh

ebpf-xdp-enable:
	@bash scripts/enable_5nodes_ebpf_xdp.sh

ebpf-xdp-verify:
	@bash scripts/verify_5nodes_ebpf_xdp.sh

ebpf-xdp-disable:
	@bash scripts/disable_5nodes_ebpf_xdp.sh

node2-afxdp-enable:
	@bash scripts/enable_node2_vmmu_afxdp.sh

node2-afxdp-verify:
	@bash scripts/verify_node2_vmmu_afxdp.sh

node2-afxdp-disable:
	@bash scripts/disable_node2_vmmu_afxdp.sh

node2-sppv2-2x2-test:
	@bash scripts/test_node2_sppv2_2x2_acceptance.sh

node2-sppv2-image-e2e-test:
	@bash scripts/test_node2_sppv2_image_e2e.sh

node2-sppv2-mode-bench:
	@bash scripts/bench_node2_sppv2_modes.sh

app-anti-reorder-replay-bench:
	@bash scripts/bench_app_anti_reorder_replay.sh

spp-vs-baselines-min-bench:
	@bash scripts/bench_spp_vs_baselines_minimal.sh

cloud-vs-spp-image-task:
	@bash scripts/compare_cloud_vs_spp_image_task.sh

api-contract-v1-gate:
	@bash scripts/api_contract_v1_gate.sh

multi-uav-demo:
	@bash scripts/run_multi_uav_coord_demo.sh

cloud-direct-vmmu-demo:
	@bash scripts/run_cloud_direct_vmmu_demo.sh

cloud-edge-mavsim-demo:
	@bash scripts/run_cloud_edge_mavsim_demo.sh

cloud-edge-controller-demo:
	@bash scripts/run_cloud_edge_memory_controller_demo.sh
