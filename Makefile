SHELL := /bin/bash

.PHONY: vmmu-regression vmmu-up vmmu-down dpdk-3proto-test ebpf-xdp-enable ebpf-xdp-verify ebpf-xdp-disable node2-afxdp-enable node2-afxdp-verify node2-afxdp-disable node2-sppv2-2x2-test api-contract-v1-gate multi-uav-demo cloud-direct-vmmu-demo cloud-edge-mavsim-demo cloud-edge-controller-demo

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
