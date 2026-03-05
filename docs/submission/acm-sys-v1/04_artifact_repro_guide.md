# Artifact 复现指南（最小可执行）

## 1. 环境要求
- Linux + Docker + OVS + DPDK
- 仓库：`/home/zyren/VMMU`

## 2. 一键最小验证序列

```bash
cd /home/zyren/VMMU

# 1) 语义防线最小注入
bash scripts/test_m0_semantics_guards.sh

# 2) 100 UAV 正确性与隔离
bash scripts/test_100_region_correctness.sh

# 3) fail-close 行为验证
bash scripts/test_policy_daemon_failclose.sh
```

## 3. 预期关键信号
- `PASS: m0_semantics_test`
- `CHECK_PASS writer=17 observer=18`
- `FAILCLOSE_SUMMARY`
- `[test100] PASS`

## 4. 已知注意事项
- `scripts/vmmu_regression_gate.sh` 依赖 `scripts/run_vmmu_realnet_simulation.sh`，当前仓库未包含该脚本，投稿复现不依赖该入口。
- 若容器环境被污染，先执行：

```bash
bash scripts/down_vmmu_ovs_docker_env.sh || true
bash scripts/up_vmmu_ovs_docker_env.sh
```

## 5. 结果留档建议
- 每次运行生成一份报告到 `docs/dev/reports/`。
- 报告至少包含：日期、命令、结果、通过判定。
