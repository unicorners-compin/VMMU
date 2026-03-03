# VMMU API Contract v1（冻结草案）

日期：2026-03-03  
状态：`Draft-Frozen`（接口冻结，允许仅做向后兼容增强）

## 1. 目的

本文件用于冻结当前 VMMU 对外行为契约，作为后续工业化迭代与回归门禁基线。  
本版本覆盖：

- `vmmu_api`（上层调用接口）
- `runtime_client`（客户端语义调用）
- `runtime`（服务端状态码与协议常量）

## 2. 线长与协议常量（冻结）

来自 `runtime.h`：

- `FC_RUNTIME_HDR_LEN == 64B`
- `FC_RUNTIME_DATA_MAX == 1024B`
- `FC_RUNTIME_PAYLOAD_LEN == 1088B`
- 操作码集合：
  - `REMOTE_MALLOC(1)`
  - `WRITE(2)`
  - `READ(3)`
  - `FREE(4)`
  - `WRITE_UNRELIABLE(5)`
  - `COMMIT(6)`
  - `QUERY(7)`

冻结规则：

- v1 不允许变更上述常量与 opcode 编号。
- 新能力仅可通过向后兼容方式增加，不得破坏既有编码含义。

## 3. vmmu_api 契约（冻结）

文件：`flowcore_l2fwd_optimize_v3/vmmu_api.h`

### 3.1 句柄与绑定

- `vmmu_open(...)` / `vmmu_open_dpdk(...)`
  - 成功返回非空句柄，失败返回 `NULL`。
  - `session_id==0` 视为非法输入（失败）。
- `vmmu_bind_peer(...)`
  - 支持更新同 `token64` 对应的 `peer_ip` 映射。

### 3.2 生命周期

- `vmmu_malloc(...)` / `vmmu_malloc_on(...)`
  - 成功返回 `FC_RUNTIME_OK`，并填充 `vmmu_ptr`。
- `vmmu_free(...)`
  - 成功后该 `ptr` 生命周期结束，不再可用于 `store/load/commit/wait`。

### 3.3 读写与提交

- `vmmu_store(...)`
  - 边界越界返回 `FC_RUNTIME_ERANGE`。
- `vmmu_load(...)`
  - 内部分段读取，调用方不需按 `1024B` 手工切片。
- `vmmu_commit(...)`
  - 生成 `epoch_id` 并发起 commit 语义提交。
- `vmmu_wait(...)`
  - 轮询 `query` 直到达成或超时。
  - 超时返回负错误（当前实现为 `-ETIMEDOUT`）。

## 4. runtime_client 契约（冻结）

文件：`flowcore_l2fwd_optimize_v3/runtime_client.h`

### 4.1 初始化与默认行为

- `fc_runtime_client_init(...)`
  - `timeout_ms==0` 时内部默认 100ms。
  - 默认 `session_id=1`。
- `fc_runtime_client_init_dpdk(...)`
  - 当前强制 `max_inflight=1`（稳定优先）。

### 4.2 会话与请求

- `fc_runtime_client_set_session(...)`
  - `session_id==0` 返回 `FC_RUNTIME_EINVAL`。
- `req_id` 必须单调分配（当前已实现原子分配）。

### 4.3 重放幂等策略（冻结）

- 对 `WRITE/FREE`：
  - `FC_RUNTIME_EREPLAY` 与 `FC_RUNTIME_ELATE_REPLAY` 视为幂等可接受结果。
- 对其他 opcode：
  - 不默认吞并重放错误。

### 4.4 统计字段（冻结）

`fc_runtime_client_get_stats` 最低保证提供：

- `retry`
- `timeout_err`
- `retx_fast`
- `retx_recover`
- `recover_round`
- `mismatch_err`
- `rx_err`
- `pending_busy`

## 5. runtime 状态码语义（冻结）

文件：`flowcore_l2fwd_optimize_v3/runtime.h`

- `FC_RUNTIME_OK`：成功
- `FC_RUNTIME_EINVAL`：参数非法/语义非法
- `FC_RUNTIME_ENOMEM`：资源不足（内存）
- `FC_RUNTIME_ENOTFOUND`：对象不存在
- `FC_RUNTIME_ERANGE`：越界或范围非法
- `FC_RUNTIME_ENOSPACE`：槽位/容量不足
- `FC_RUNTIME_EUNSUPPORTED`：能力未实现或当前模式不支持
- `FC_RUNTIME_EREPLAY`：窗口内重放
- `FC_RUNTIME_ELATE_REPLAY`：超窗口/旧代次重放

冻结规则：

- v1 内不得重定义上述状态码数值与基础语义。

## 6. 明确非目标（v1 不承诺）

- 不承诺多客户端跨线程并发共享同一个 client 句柄的可扩展性能。
- 不承诺 DPDK 路径下 `max_inflight>1`（当前安全策略为 1）。
- 不承诺热更新协议字段。

## 7. 兼容性原则

- 允许新增统计字段、脚本、文档。
- 允许新增向后兼容接口（新函数名）。
- 不允许改变现有函数签名语义与状态码数值。

## 8. 验收清单（可执行）

推荐一键执行：

```bash
make -C /home/zyren/VMMU api-contract-v1-gate
```

### 8.1 编译与本地语义

```bash
make -C /home/zyren/VMMU/flowcore_l2fwd_optimize_v3 vmmu-api-demo runtime-dpdk-server -j4
cd /home/zyren/VMMU/flowcore_l2fwd_optimize_v3 && ./vmmu-api-demo 4096 mock
```

通过标准：

- 构建成功
- 输出包含 `PASS: bytes=... transport=mock`

### 8.2 Docker/OVS 回归

```bash
make -C /home/zyren/VMMU vmmu-regression KEEP_ENV=1 PROFILES=baseline DURATION=1 RUNS_PER_CASE=1 ACK_WINDOW=16 PAYLOAD=262144 BASELINE_PROFILE=custom CASE_TIMEOUT_SEC=25
```

通过标准：

- `overall_health=PASS`
- `fail_cases=0`

### 8.3 并发保护压力回归

```bash
cd /home/zyren/VMMU
LOOPS=10 bash scripts/m1_session_lock_stress.sh
```

通过标准：

- 输出 `done: pass=10/10`

脚本实现：

- `scripts/api_contract_v1_gate.sh`

## 9. 变更流程

- 任意破坏性变更需新建 `api-contract-v2.md`。
- v1 期间所有行为调整需先更新本文件，再改代码。

## 10. 关联约定

多 UAV 协同场景的内存语义约定见：

- `docs/dev/memory-model-v1.md`
