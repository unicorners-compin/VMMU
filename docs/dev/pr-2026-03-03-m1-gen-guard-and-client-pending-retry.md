# PR：M1并发正确性第一步（generation防旧包 + client保守pending/retry）

日期：2026-03-03  
范围：
- `flowcore_l2fwd_optimize_v3/runtime.c`
- `flowcore_l2fwd_optimize_v3/runtime_client.h`
- `flowcore_l2fwd_optimize_v3/runtime_client.c`
- `flowcore_l2fwd_optimize_v3/runtime_udp_bench.c`

## 1. 背景

当前 VMMU 已具备基本语义链路，但在 M1（并发正确性）上仍有两个风险点：

1. `region_id` 命中但 `generation` 过期时，服务端返回语义不够明确，容易与普通未命中混淆。  
2. `runtime_client` 在被误并发调用时缺少明确保护和可观测统计，排障成本高。

本次目标是 **correctness-first**，在不改 `vmmu_api` 对外接口的前提下，做低风险增强。

## 2. 主要改动

## 2.1 服务端 generation 防旧包语义收敛

文件：`runtime.c`

1. 新增 `region_find_checked(region_id, generation, out)`：
   - `FC_RUNTIME_OK`：`region_id + generation` 完全匹配
   - `FC_RUNTIME_ENOTFOUND`：找不到该 `region_id`
   - `FC_RUNTIME_ELATE_REPLAY`：`region_id` 存在但请求 `generation` 更旧
   - `FC_RUNTIME_EINVAL`：`generation` 非旧包但不匹配（异常输入）

2. 将以下路径统一改为使用 `region_find_checked`：
   - `WRITE/WRITE_UNRELIABLE`
   - `READ`
   - `COMMIT`
   - `QUERY`
   - `FREE`
   - `fc_runtime_ctrl_commit`
   - `fc_runtime_ctrl_query`

3. 将超窗口 replay 状态返回修正为 `FC_RUNTIME_ELATE_REPLAY`（此前为 `EREPLAY`）。

效果：旧代次延迟包可被明确识别，不再与普通未命中混在一起。

## 2.2 客户端幂等与重试路径增强（保守版）

文件：`runtime_client.c/.h`

1. 幂等接受规则扩展：
   - `runtime_is_idempotent_replay_ok` 由仅接受 `EREPLAY`，扩展为同时接受 `ELATE_REPLAY`
   - 仍仅对 `WRITE/FREE` 生效

2. 新增单请求 in-flight 保护（防误并发）：
   - `pending_active`
   - `pending_req_id`
   - `pending_opcode`
   - 在 `runtime_exchange_retry` 入口用原子 CAS 获取“单飞”权限
   - 如被并发占用，返回 `FC_RUNTIME_EUNSUPPORTED` 并记统计

3. 增加细分统计字段：
   - `stat_mismatch_err`
   - `stat_rx_err`
   - `stat_pending_busy`
   - 对应导出到 `fc_runtime_client_stats`

4. 在 `runtime_exchange_retry` 中按错误类型记账：
   - `FC_RUNTIME_EIO_MISMATCH` -> `mismatch_err`
   - `FC_RUNTIME_EIO_RX` -> `rx_err`
   - 负错误统一记入 `timeout_err`

## 2.3 bench 统计输出增强

文件：`runtime_udp_bench.c`

`runtime stats` 增加打印：
- `mismatch_err`
- `rx_err`
- `pending_busy`

用于快速观察并发误用/错包路径是否发生。

## 3. 与顾问争执后的取舍记录

顾问第一轮给出“多 inflight + 大 pending table”激进方案。  
本 PR 未采纳原因：
1. 当前 `runtime_exchange` 是同步核心路径，直接异步化改动面过大。  
2. 回归风险高，不满足“一周内可独立合入/回滚”的要求。  

本 PR 采纳的是保守方案：
- 不改对外接口
- 先收敛错误语义与误并发保护
- 通过统计增强为后续 PR 提供依据

## 4. 验证记录

已验证通过：

```bash
make -C /home/zyren/VMMU/flowcore_l2fwd_optimize_v3 vmmu-api-demo runtime-dpdk-server -j4
```

说明：
- `runtime_udp_bench` 在当前仓库内单独构建本就存在链接配置问题（历史问题），不属于本次改动引入。
- 本次未改 `vmmu_api` 对外接口签名。

## 5. 风险与回滚

风险：
1. 若上层历史代码“错误地并发复用同一个 client”，现在会更早暴露（`pending_busy` 增加/直接返回错误）。  
2. `ELATE_REPLAY` 显式化后，日志统计口径会与过去略有差异。  

回滚：
- 本 PR 文件可整体回滚，不依赖协议字段扩展，不影响 wire ABI（仍为 1088B 固定）。

## 6. 下一步（M1后续）

1. 在 `runtime_client` 中补“可重试错误白名单”并细化 backoff 策略。  
2. 增加最小并发测试脚本（同 client 并发误用、跨 client 并发正常）。  
3. 继续推进第二步 PR：并发访问下 session/replay window 保护策略。
