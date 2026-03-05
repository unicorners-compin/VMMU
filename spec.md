# VMMU 规格说明（Spec）

## 1. 项目愿景
VMMU 项目的目标是：在现有 SRv6/DPDK 生产转发体系上，构建一套可工程化落地的“类 RDMA 一侧远程内存访问能力”，并保持原有转发语义不被破坏。

换句话说，我们希望 Flowcore 在网络层提供以下能力：
- 像 RDMA 一样对远端内存进行一侧操作（remote malloc/write/read/free）；
- 但不依赖 RoCE/iWARP 的完整协议栈与硬件 offload；
- 以可控、可观测、可演进的方式在生产网络中运行。

## 2. 项目目标

### 2.1 功能目标
- 支持四个核心操作码（opcode）：
  - `remote_malloc`
  - `write`
  - `read`
  - `free`
- 支持 `fc10 -> fc11` 的远端内存申请、分块写入、完成确认、释放闭环。
- 支持写入完成后向宿主机用户态程序发送 doorbell 事件。

### 2.2 协议目标
- 固定单包负载大小 `1088B`。
- 前 `64B` 仅作为控制头，不得挤占数据本体。
- 后 `1024B` 为数据区，作为高速写入单元（对齐 AVX512 优化路径）。
- `remote_malloc/free` 使用 `IPv6:vaddr` 的地址语义。

### 2.3 工程目标
- 在容器化环境内稳定运行（runtime 在 flowcore 内部，不在主 l2fwd 内）。
- 支持滑动窗口传输与分批 ACK。
- 提供可观测性（吞吐、时延、丢包、重传、乱序、完成延迟、内存水位等）。

## 3. 非目标（明确不做）
- 不追求 RoCE/iWARP verbs 接口兼容。
- 不要求 NIC 硬件 RDMA offload。
- 不替换现有 IPv4/IPv6/SRv6 主控制平面。

## 4. 系统边界与角色
- `fc10`：发送端（发起 remote_malloc / write / read / free 请求）。
- `fc11`：接收端（运行远端 runtime，负责内存管理和数据落地）。
- `flowcore`：runtime 所在执行体（`l2fwd-plugin-host`）。
- `host-agent`：接收 doorbell 的宿主机用户态程序。

## 5. 核心数据模型
- `session_id`：会话标识，区分不同发送/接收链路上下文。
- `region_id`：远端内存区域标识。
- `generation`：区域代次，防止 free 后旧包误写新区域。
- `peer_ip(128bit)`：远端节点 IPv6 身份。
- `vaddr(64bit)`：远端逻辑地址基址。
- `chunk_id / total_chunks`：分块写入序列。
- `ack_window`：滑动窗口 ACK 粒度。

## 6. 协议约束
- 控制头固定 64B，数据区固定 1024B。
- 所有操作必须做边界校验：`vaddr + offset + len <= region_size`。
- write 支持乱序与重复包，接收端必须去重。
- 只有“区域全部分块写齐”才允许发 `complete ack`。

## 6.1 不可违背约束（MUST）
- 云端与 edge 的主数据通道必须采用 DPDK 数据面实现（`rte_eth_rx_burst/tx_burst` 等），不得以内核 UDP/TCP socket 通道作为主路径。
- `ip:port` 只允许出现在调试/兼容工具链，不得作为论文主结果、主分支默认链路或生产基线链路。
- 云端控制算法接口层只面向 `vmmu_read/vmmu_write/...` 语义，不将“端口配置”作为算法正确性的前提条件。
- 若存在 socket 化实现，必须在文档与评测中明确标记为 `legacy/debug path`，并与 `dpdk-mainline path` 严格区分。

## 6.2 工程语义子集（V1，当前基线）
为避免“全局一致性”理论过早扩张，当前主线采用以下可落地语义：
- 单写者模型：
  - 每个 `uav.cmd region` 仅允许一个控制器写入（single-writer）。
  - 多写者仲裁（优先级/租约）不属于 V1 必做项。
- 单调版本模型：
  - 命令载荷至少包含 `round_id`（后续可扩展 `epoch, round_id`）。
  - runtime 只接受“更新版本”，旧版本视为过期，不得覆盖新状态。
- 成功判定模型：
  - 一次 `vmmu_write` 成功必须同时满足：
    1. runtime 返回 ACK（协议成功）；
    2. 回读版本匹配（数据成功）。
  - 仅收到本地发送成功，不得判定为业务成功。
- 失败关闭（fail-close）模型：
  - 连续超时/错误超过阈值时，必须停止继续下发该 UAV 新指令，并上报错误。
  - 禁止“假设成功继续推进”的 fail-open 行为。
- 会话与重放模型：
  - `session_id` 必须在同一测试拓扑下可追踪且稳定；
  - 切换 session 不得导致 `req_seq` 非法回退；
  - replay/late-replay/timeout 必须可观测（日志+指标）。

### 6.2.1 最小语义防线（M0，必须）
- `control/state` 分区：
  - `state region` 只允许 edge runtime 写、云端读；
  - `cmd region` 只允许云端控制器写、edge runtime 读。
- `cmd_seq` 防重复：
  - `cmd` 结构内必须携带单调序号（V1 复用 `round_id`）；
  - edge 仅执行 `cmd_seq > last_cmd_seq` 的新命令。
- `state_tick` 新鲜度：
  - `state` 结构内必须携带状态 tick（V1 复用 `round_id`）；
  - 云端仅以 `state_tick` 前进的状态推进本轮调度。

## 6.3 云-edge 语义一致性约束（MUST，论文与工程共同基线）
本项目当前阶段只要求“云端 API 语义与 edge runtime 执行语义一致”，不引入全局分布式内存一致性协议。
- 语义范围：
  - 仅保证单 `region_id + generation + session_id` 内的一致语义；
  - 不要求跨 region、跨 UAV 的全局顺序一致性。
- 四条强约束：
  - `read-after-write`：同一 region 内 `write -> commit -> wait -> read` 必须可读到新值。
  - `exactly-once effect（会话内）`：重复包/重放包不得导致状态二次污染。
  - `isolation`：不同 UAV 的 region 必须互相隔离，互不覆盖。
  - `bounded completion`：`wait` 必须在超时内成功或返回明确失败码，禁止悬空。
- 责任边界：
  - runtime 负责语义执行与防重放；
  - 调度算法负责跨 UAV 的策略组合，不由 runtime 提供“全局一致性”。

## 7. 可靠性与流控要求
- 采用滑动窗口模型，支持分批 ACK 与最终完成 ACK。
- 发送端需实现超时重传、重试上限、退避策略。
- 接收端需维护 chunk bitmap，用于乱序重组与重复抑制。
- 支持网络波动下的降级策略（窗口收缩、发送限速）。

## 8. 安全性要求
- 接入白名单（peer IPv6 + 接口范围）。
- 控制包完整性认证（建议 HMAC）。
- 重放防护（session_id + req_id + 窗口）。
- 内存访问严格校验，free 后禁止旧代次写入。

## 9. 性能目标（阶段性）
- 在既定硬件条件下，达到接近链路上限吞吐。
- 协议额外开销可控（目标 < 10%）。
- P99 写入完成时延稳定，且在波动网络下可恢复。
- 1024B 写入路径优先使用 AVX512，CPU 不支持时自动回退。

## 10. 可观测性要求
- 指标：
  - 吞吐（Gbps/pps）
  - RTT / 完成时延
  - 丢包率 / 重传率
  - 乱序深度 / 重复包率
  - doorbell 延迟
  - runtime 内存占用与碎片率
- 结构化日志最少字段：
  - `session_id`
  - `region_id`
  - `generation`
  - `req_id`
  - `chunk_id`

## 11. 里程碑
- M1：协议闭环正确性（容器内最小 e2e）。
- M2：fc10 -> fc11 真实链路可用（滑窗 + 完成反馈）。
- M3：网络波动与故障注入下的可靠性加固。
- M4：安全能力落地（认证、重放防护、白名单）。
- M5：生产就绪评审（SLO、压测、稳定性、运维手册）。

## 12. 完成定义（DoD）
- P0 问题全部关闭。
- 24h 稳定性压测通过（无崩溃、无明显泄漏）。
- 故障注入测试通过。
- 安全检查项通过。
- 发布文档、回滚方案与值班手册齐备。

## 13. 正确性验收清单（命令级，V1）
以下命令为当前主线“正确性与完备性”最小验收集：
- 基础正确性（100 UAV / 100 region）：
  - `bash scripts/test_100_region_correctness.sh`
  - 通过条件：输出包含 `RESULT: OK`、`CHECK_PASS writer=17 observer=18`、`[test100] PASS`。
- 时延与速率基线（短跑）：
  - `BENCH_ITER=12 bash scripts/test_100_region_correctness.sh`
  - 通过条件：输出 `BENCH_SUMMARY` 且 `pair_err=0`。
- 时延与速率基线（长跑）：
  - `BENCH_ITER=30 bash scripts/test_100_region_correctness.sh`
  - 通过条件：`pair_err=0`，并记录 `latency_us_p50/p95/p99` 与 `op_per_sec`。
- 退化定位（按轮次曲线）：
  - 观察 `BENCH_ITER idx=...` 每轮输出，确认是否出现错误攀升或时延漂移。
- 回归门禁（建议）：
  - 若出现 `err_write_enotfound>0` 或 `err_write_ereplay>0`，判定回归失败，禁止合入主线。
- 云-edge 语义一致性门禁（必须）：
  - `read-after-write`：
    - `bash scripts/test_100_region_correctness.sh`
    - 通过条件：输出包含 `CHECK_PASS writer=17 observer=18`（写后读一致）。
  - `exactly-once effect` 与 `bounded completion`：
    - `bash scripts/test_policy_daemon_failclose.sh`
    - 通过条件：输出包含 `FAILCLOSE_SUMMARY`，且出现 `freeze` 与 `unfreeze` 事件；无“假成功继续推进”。
  - `isolation`：
    - `bash scripts/test_100_region_correctness.sh`
    - 通过条件：100 region 场景下无跨 region 污染告警，整体 `RESULT: OK`。
