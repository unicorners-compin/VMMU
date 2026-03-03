# 单核/双核验证结论记录（2026-02-27）

## 1. 背景与目标

本阶段目标：

- 在 `dpdk_10 -> dpdk_11` 环境下验证 VMMU 方案在“可靠性不放弃”的前提下，是否能逼近无确认（no-ack）吞吐。
- 明确性能瓶颈到底在数据面还是控制面。
- 为后续 NIC/DPU 版本提供可复用的协议与运行时策略依据。

## 2. 本次代码变更范围

- 新增协议扩展原语：`remote_commit`、`remote_query`。
- bench 支持：
- `single alloc` 模式（一次 `remote_malloc`，最终 `remote_free`）。
- `commit/query` 模式与频率参数：`FC_COMMIT_INTERVAL`、`FC_QUERY_INTERVAL`。
- `pull_reliable` 增加异步 bitmap 指导模式：`FC_ASYNC_BITMAP=1`。
- 诊断开关（收端 runtime）：
- `FC_SKIP_SHADOW_BITMAP=1`
- `FC_SKIP_BITMAP_TRACK=1`

## 3. 核心实验与数据

### 3.1 单核：commit/query 频率对吞吐的影响（40s, 1MiB, single alloc）

- `FC_SINGLE_ALLOC=1 FC_UNRELIABLE_WRITE=1`
- 结果：`2.203 Gbps`

- `FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_COMMIT_INTERVAL=1 FC_QUERY_INTERVAL=32`
- 结果：`0.392 Gbps`
- `retry split: write=0 commit=34 query=0`

- `FC_SINGLE_ALLOC=1 FC_COMMIT_QUERY=1 FC_COMMIT_INTERVAL=64 FC_QUERY_INTERVAL=256`
- 结果：`1.933 Gbps`
- `retry split: write=0 commit=6 query=0`

结论：

- 性能下降主因在 `commit`（同步控制路径），不是 `write`。
- 降低 commit 频率可显著逼近 no-ack 吞吐。

### 3.2 双核“数据面/控制面分离”原型（30s, 1MiB, single alloc）

- 单核 `commit_query`（`commit=64, query=256`）：`1.512 Gbps`
- 双核 `commit_query_dual`（`FC_COMMIT_DUAL=1`）：`0.738 Gbps`

结论：

- 当前双核原型功能可跑通，但性能低于单核。
- 原因不是“分核思路错误”，而是当前实现仍存在较高同步/调度成本，尚未形成真正低耦合异步流水。

### 3.3 pull-reliable：bitmap 修复策略对比（4MiB, 120轮）

- `FC_PULL_RELIABLE=1 FC_PULL_VERIFY_MAX=1`：`0.290 Gbps`
- `FC_PULL_RELIABLE=1 FC_PULL_VERIFY_MAX=2`：`0.575 Gbps`
- `FC_PULL_RELIABLE=1 FC_PULL_VERIFY_MAX=4`：`0.287 Gbps`

结论：

- 修复轮次不是越大越好，当前环境下 `2` 轮最优。
- 过多修复轮次会被控制开销反噬。

### 3.4 pull-reliable 同步修复 vs 异步 bitmap 指导（4MiB, 120轮）

- 旧模式（读后立即按块补）：`0.202 Gbps`
- 新模式（`FC_ASYNC_BITMAP=1`，先收集缺块再统一补）：`0.601 Gbps`

结论：

- “bitmap 指导 + 批量补缺”方向有效，明显优于同步逐块修复。

### 3.5 收端 cache 假设验证（30s, write-only, single alloc）

- baseline：`2.383 Gbps`
- `FC_SKIP_SHADOW_BITMAP=1`：`2.338 Gbps`
- `FC_SKIP_SHADOW_BITMAP=1 FC_SKIP_BITMAP_TRACK=1`：`2.264 Gbps`

结论：

- 在 write-only 路径下，关闭 bitmap/shadow 写入没有带来提升。
- 当前主要瓶颈不在收端 cache 写放大，而在控制面交互开销。

## 4. 结论（当前阶段）

1. 数据面能力已验证：no-ack 路径可稳定到 `2Gbps+`（当前环境）。
2. 可靠增强路径的主要性能损耗来自控制面同步（尤其是 commit）。
3. “高频控制闭环”不适合作为默认快路径。
4. 可行方向：
- 默认快路径：连续写 + 稀疏控制（commit/query 降频）
- 恢复路径：异步 bitmap 指导 + 批量补缺
- 最终收敛：发送完成后进入 drain/repair，再 free

## 5. 后续建议（不改变目标，只优化落地）

- 保持“可靠性必须具备”原则不变。
- 将可靠机制从“每轮同步阻塞”转为“窗口化异步收敛”。
- 继续以以下指标作为验收：
- 吞吐（Gbps）
- retry 分布（write/commit/query）
- 收敛时延（drain 完成时间）
- 软失败次数（`ERANGE/ENOTFOUND/EREPLAY`）

