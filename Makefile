SHELL := /bin/bash

.PHONY: vmmu-regression vmmu-up vmmu-down

vmmu-regression:
	@bash scripts/vmmu_regression_gate.sh

vmmu-up:
	@bash scripts/up_vmmu_ovs_docker_env.sh

vmmu-down:
	@bash scripts/down_vmmu_ovs_docker_env.sh
