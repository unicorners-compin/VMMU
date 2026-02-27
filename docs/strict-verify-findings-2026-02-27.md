# 严格校验阶段结论记录（2026-02-27）

## 1. 目的

在现有 VMMU 原语与新 commit/query 语义下，验证是否可在当前软件环境中达到“0 丢包/0 错写”。

本轮重点：

- 对 single-alloc 复用模式做严格端到端一致性验证。
- 明确失败是否来自链路丢包，还是来自覆盖写语义缺口。

## 2. 本轮代码变更

- runtime 头新增 `FC_RUNTIME_F_EPOCH_LAST` 标志。
- client 写路径在 epoch 最后一个 chunk 自动置 `EPOCH_LAST`。
- runtime 维护增量状态（`expected_chunks/received_chunks/highest_seen/epoch_last_seen`），
  使 commit/query 判定走 O(1) 路径，减少同步扫描开销。
- bench 新增：
- `FC_EPOCH_BYTES`（按字节触发 commit）
- `FC_STRICT_VERIFY`（每轮 readback 比对）

## 3. 关键测试与结果

### 3.1 性能对照（30s, payload=1MiB, single-alloc）

- no-ack: `2.155 Gbps`
- commit/query（round_interval=64）: `1.599 Gbps`
- commit/query（epoch_bytes=2MB）: `0.737 Gbps`
- commit/query（epoch_bytes=64MB）: `1.931 Gbps`

结论：

- 控制面触发粒度对吞吐影响极大。
- 小 epoch 触发 commit 过于频繁，吞吐显著下降。
- 大 epoch（64MB）可明显逼近 no-ack 基线。

### 3.2 60s 稳定性（payload=1MiB, single-alloc）

- commit/query + `epoch_bytes=64MB`: `1.747 Gbps`
- no-ack: `2.322 Gbps`

结论：

- 64MB epoch 策略稳定可跑。
- 控制面损耗仍在，但已显著低于高频 commit 方案。

### 3.3 严格一致性验证（readback）

#### Case A: single-alloc（一次 malloc，跨轮覆盖写）

命令（简化）：

- `FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_COMMIT_INTERVAL=1 FC_QUERY_INTERVAL=1 FC_STRICT_VERIFY=1`

结果：

- 在 round=122 失败：`err=4 (ERANGE)`

结论：

- 当前 single-alloc 复用语义下，不能宣称 0 丢包/0 错写。
- 失败不是纯吞吐问题，而是“覆盖写/代次隔离”语义未补齐。

#### Case B: per-round malloc/free（每轮新 region）

命令（简化）：

- `FC_COMMIT_QUERY=1 FC_COMMIT_INTERVAL=1 FC_QUERY_INTERVAL=1 FC_STRICT_VERIFY=1`

结果：

- 120 轮全部通过，`retry=0`

结论：

- 在每轮新 region 模式下，本轮测试范围内可达到 0 错写。

## 4. 当前问题定位（核心）

问题根因已收敛为：

- single-alloc 场景下的“同地址跨轮覆盖写”语义未完整定义与隔离。
- 这属于可靠性与内存语义问题，不是单纯性能调优问题。

## 5. 下一步必须补齐的语义

为了在 single-alloc 下做到可证明的 0 错写，需要至少补齐：

1. 覆盖写约束（v1）
- durable 前禁止覆盖同一范围；或
- 覆盖写必须带 fence 并等待 durable。

2. 代次隔离
- 包级携带并校验 `(object_id, alloc_gen)`。
- 防止旧包在复用场景污染新轮次内容。

3. epoch 完成与可见性边界
- 使用 `epoch_id + chunk_seq + epoch_chunk_count + EPOCH_LAST`。
- 对上层区分 send-complete 与 durable-complete。

## 6. 阶段结论

- 问题已定位，不再是“盲目调参”。
- 方向正确：先补语义，再继续性能优化。
- 在语义未补齐前，single-alloc 不能作为“0 丢包”结论依据。

