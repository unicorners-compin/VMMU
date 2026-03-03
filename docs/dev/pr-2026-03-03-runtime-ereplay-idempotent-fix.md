# PR 草稿：修复 EREPLAY 误失败（WRITE/FREE 幂等化）

## 关联 Issue
- [issues/2026-03-03-runtime-ereplay-idempotent-fix.md](/home/zyren/VMMU/issues/2026-03-03-runtime-ereplay-idempotent-fix.md)

## 变更摘要
1. 在 `runtime_client.c` 新增 `runtime_is_idempotent_replay_ok(opcode, err)`。
2. `send_write_chunk(...)` 的 ACK 路径中，`WRITE` 收到 `FC_RUNTIME_EREPLAY` 直接按成功返回。
3. `fc_runtime_client_remote_free(...)` 收到 `FC_RUNTIME_EREPLAY` 直接按成功返回。
4. 未放宽 `REMOTE_MALLOC/READ/QUERY` 的 replay 处理，避免丢失返回数据造成状态错位。

## 变更原因
在 UDP+netem 退化场景，ACK 丢失触发同 `req_id` 重传，服务端严格防重放返回 `EREPLAY`。该场景对 `WRITE/FREE` 本质是“已执行重传”，继续报错会把成功误判成失败，直接导致 `runtime_rc_8/9`。

## 测试证据
- 回归命令：
  - `cd /home/zyren/VMMU && PROFILES=metro,harsh DURATION=2 RUNS_PER_CASE=3 ACK_WINDOW=16 PAYLOAD=262144 bash scripts/run_vmmu_realnet_simulation.sh`
- 报告：
  - [docs/dev/reports/2026-03-03_192121-realnet-sim.md](/home/zyren/VMMU/docs/dev/reports/2026-03-03_192121-realnet-sim.md)
- 关键结果：
  - `metro`: reliable/hybrid_no_repair/hybrid_repair 全部 `rc=0`, `ok_runs=3/3`
  - `harsh`: reliable/hybrid_no_repair/hybrid_repair 全部 `rc=0`, `ok_runs=3/3`

## 风险评估
- 优点：最小改动，快速消除 ACK 丢失导致的误失败。
- 风险：若服务端 replay 判定异常，客户端可能把异常当成功。
- 缓解：后续补 replay 统计和服务端响应缓存方案，支持更强一致性证明。

## 回滚方案
- 回滚本 PR 中 `runtime_client.c` 对 `FC_RUNTIME_EREPLAY` 的容错映射逻辑即可恢复原行为。

## Git Flow 对齐
- 分支：`feature/30-runtime-correctness-repro`
- 提交类型：`fix(runtime-client): ...`
- 合并目标：`develop`（按仓库 `docs/git-flow.md`）
