SHELL := /bin/bash

.PHONY: vmmu-regression vmmu-up vmmu-down api-contract-v1-gate multi-uav-demo

vmmu-regression:
	@bash scripts/vmmu_regression_gate.sh

vmmu-up:
	@bash scripts/up_vmmu_ovs_docker_env.sh

vmmu-down:
	@bash scripts/down_vmmu_ovs_docker_env.sh

api-contract-v1-gate:
	@bash scripts/api_contract_v1_gate.sh

multi-uav-demo:
	@bash scripts/run_multi_uav_coord_demo.sh
