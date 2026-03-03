# PR: API Contract v1 可执行门禁（Phase 1）

日期：2026-03-03  
作者：Codex  
状态：Done

## 1. 背景

当前仓库已有：

- `docs/dev/api-contract-v1.md`（接口/语义冻结草案）
- `scripts/vmmu_regression_gate.sh`（Docker/OVS 回归门禁）
- `scripts/m1_session_lock_stress.sh`（并发压力回归）

问题：契约文档是“描述性”，缺少“一键可执行”的统一验收入口。

## 2. 目标

把 API v1 契约变成工程门禁能力，满足：

- 单入口执行（便于 git flow 分支合并前验证）
- 真实运行（编译 + mock 语义 + docker/ovs 回归 + 压力回归）
- 可追踪日志（失败后能快速定位）

## 3. 变更列表

### 3.1 新增脚本

文件：`scripts/api_contract_v1_gate.sh`

顺序执行四步：

1. 编译：`vmmu-api-demo` + `runtime-dpdk-server`
2. 本地语义：`./vmmu-api-demo 4096 mock` 且校验 PASS 行
3. 真实回归：`make vmmu-regression` 且校验 gate PASS 标记
4. 压力回归：`LOOPS=10 bash scripts/m1_session_lock_stress.sh` 且校验 `pass=10/10`

输出：

- 统一 PASS/FAIL 码
- 四类日志路径（build/demo/regression/stress）

### 3.2 Makefile 入口

文件：`Makefile`

- 新增目标：`api-contract-v1-gate`
- 命令：`bash scripts/api_contract_v1_gate.sh`

### 3.3 契约文档补充

文件：`docs/dev/api-contract-v1.md`

- 在“验收清单”前新增推荐一键命令：
  - `make -C /home/zyren/VMMU api-contract-v1-gate`
- 增加脚本路径声明，保证文档与实现可追踪。

## 4. 验收与判定

执行命令：

```bash
make -C /home/zyren/VMMU api-contract-v1-gate
```

通过标准：

- step1 编译通过
- step2 demo 输出匹配：`PASS: bytes=4096 epoch=1 transport=mock`
- step3 回归输出包含：`[gate] PASS: regression gate passed`
- step4 压力输出包含：`[m1-stress] done: pass=10/10`

## 5. 风险与边界

- 脚本 step3/step4 依赖 Docker/OVS 与宿主网络权限；在受限沙箱会失败。
- 该阶段不引入新协议语义，仅把既有契约固化为可执行门禁。
- 若后续需要更快 CI，可增加 `FAST_MODE` 降低 step4 循环次数（保持默认严格门槛不变）。
