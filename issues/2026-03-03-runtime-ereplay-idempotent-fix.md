# Issue: 退化链路下 EREPLAY 误判导致 reliable/hybrid 失败

## 背景
在 `docker+ovs+dpdk runtime` 仿真中，`metro/harsh` 退化网络出现间歇失败：
- `runtime_rc_8`: `FAIL: write round=... err=7`
- `runtime_rc_9`: `FAIL: free once err=7`

`err=7` 对应 `FC_RUNTIME_EREPLAY`。

## 问题定义
当前服务端采用 `(session_id, req_id)` 防重放窗口。客户端 ACK 丢失后会以同一 `req_id` 重传，服务端会返回 `EREPLAY`。

这在语义上对 `WRITE/FREE` 属于“已执行请求的重传”，应按幂等成功处理；否则会把“已成功但 ACK 丢失”误判为业务失败。

## 目标
1. 消除 `runtime_rc_8/9` 中由 `EREPLAY` 引发的误失败。
2. 不改动 1088B 线长 ABI，不改协议格式。
3. 保持 `REMOTE_MALLOC/READ/QUERY` 的严格语义（避免丢失返回数据导致状态不一致）。

## 方案
- 在客户端最小改动：
  - 对 `WRITE`（需 ACK 分支）收到 `FC_RUNTIME_EREPLAY` 时，按成功返回。
  - 对 `FREE` 收到 `FC_RUNTIME_EREPLAY` 时，按成功返回。
- 不将 `EREPLAY` 放宽到 `REMOTE_MALLOC/READ/QUERY`。

## 验收标准
1. `PROFILES=metro,harsh` 回归中：`reliable/hybrid_*` 全部 `rc=0`。
2. `ok_runs` 达到 `3/3`。
3. 不引入 `baseline` 场景功能回退（编译与基础运行正常）。

## 风险
- 如果服务端错误地把非重复请求标记为 replay，客户端会被动接受成功。
- 该风险需后续通过服务端 replay 统计与 tracing 做可观测性补强。

## 非目标
- 本次不做服务端响应缓存（response replay cache）。
- 本次不做安全策略扩展，不做性能调优。
