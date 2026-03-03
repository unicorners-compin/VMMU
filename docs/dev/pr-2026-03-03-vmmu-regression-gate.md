# PR：新增一键回归门禁入口（vmmu-regression）

日期：2026-03-03  
范围：`Makefile`、`scripts/vmmu_regression_gate.sh`

## 1. 背景

当前仓库已有：
- 环境脚本：`up_vmmu_ovs_docker_env.sh` / `down_vmmu_ovs_docker_env.sh`
- 仿真脚本：`run_vmmu_realnet_simulation.sh`
- 报告健康字段：`overall_health/fail_cases/warn_cases`

但缺少一个稳定的“单命令门禁入口”，导致手工执行链路长，且无法用退出码直接作为开发门禁。

## 2. 本次目标

1. 提供统一入口：`make vmmu-regression`
2. 自动执行：环境准备 -> 矩阵仿真 -> 报告解析 -> 门禁判定
3. 输出明确退出码，便于后续接 CI/脚本
4. 在“容器仍在但网络失效”场景下自动自愈

## 3. 变更内容

## 3.1 新增根 Makefile

文件：`Makefile`

- `vmmu-regression`：执行 `scripts/vmmu_regression_gate.sh`
- `vmmu-up`：执行 `scripts/up_vmmu_ovs_docker_env.sh`
- `vmmu-down`：执行 `scripts/down_vmmu_ovs_docker_env.sh`

## 3.2 新增门禁脚本

文件：`scripts/vmmu_regression_gate.sh`

核心流程：

1. 环境处理
   - `KEEP_ENV=1`（默认）时，先执行健康检查：
     - 容器存在：`vmmu-tx/vmmu-rx`
     - `eth1` 设备存在
     - 双向 `ping` 可达
   - 健康检查失败则自动 `down + up` 重建环境
   - `KEEP_ENV!=1` 时强制重建环境

2. 执行仿真矩阵
   - 调用：`bash scripts/run_vmmu_realnet_simulation.sh`
   - 同时 tee 到 `/tmp/vmmu_regression_*.log`

3. 解析报告并门禁
   - 从日志解析 `report=...` 路径
   - 从报告提取：
     - `overall_health`
     - `fail_cases`
     - `warn_cases`
   - 门禁默认规则：
     - `overall_health == PASS`
     - `fail_cases == 0`

4. 返回退出码
   - `0`：门禁通过
   - 非 `0`：门禁失败（含脚本执行失败、报告缺失、字段不匹配）

## 4. 关键问题与修复

在首次验证中，出现两类真实问题：

1. `ovs-docker add-port` 报 “Port already attached”
   - 原因：环境已存在时重复 `up`
   - 修复：默认模式优先复用健康环境，仅异常时重建

2. `Cannot find device "eth1"` / `Network is unreachable`
   - 原因：容器存在但 OVS/veth 状态异常
   - 修复：新增健康检查并自动自愈（`down + up`）

## 5. 实测记录（本机）

### 5.1 失败样例（修复前）

- 报告：`docs/dev/reports/2026-03-03_213755-realnet-sim.md`
- 结果：
  - `overall_health: FAIL`
  - `fail_cases: 3`

### 5.2 成功样例（修复后）

执行命令（快速参数）：

```bash
make -C /home/zyren/VMMU vmmu-regression \
  PROFILES=baseline DURATION=1 RUNS_PER_CASE=1 ACK_WINDOW=16 \
  PAYLOAD=262144 BASELINE_PROFILE=custom CASE_TIMEOUT_SEC=25
```

输出报告：
- `docs/dev/reports/2026-03-03_213850-realnet-sim.md`

门禁结果：
- `overall_health=PASS`
- `fail_cases=0`
- 脚本退出码：`0`

## 6. 使用说明

默认执行：

```bash
cd /home/zyren/VMMU
make vmmu-regression
```

可调环境变量（示例）：

```bash
KEEP_ENV=0 \
PROFILES=baseline,wan \
RUNS_PER_CASE=3 \
ACK_WINDOW=16 \
PAYLOAD=262144 \
make vmmu-regression
```

## 7. 回滚方案

如需回滚本次变更，删除以下文件并移除入口：
- `Makefile`
- `scripts/vmmu_regression_gate.sh`

本次提交未修改 runtime 协议字段与数据面处理逻辑，仅新增入口与门禁包装层。

## 8. 后续计划（与 M1 并发/一致性开发衔接）

1. 把 `vmmu-regression` 作为功能分支合并前的统一检查命令
2. 在 M1 的并发改造（session 并发与一致性）中复用该门禁输出作为最小质量约束
3. 后续可按需追加更严格门禁（如 `warn_cases==0`、指定 profile 全量覆盖）
