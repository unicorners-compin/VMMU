# Session / Req 模型设计（Issue #2）

## 1. 目标
为 runtime 协议引入可验证的会话与请求序列模型，解决以下问题：
- 区分不同发送端会话上下文；
- 防止重复请求、重放请求再次生效；
- 在可控窗口内允许乱序到达。

## 2. 关键字段
- `session_id (16bit)`：会话标识，随每个请求发送。
- `req_id (32bit)`：单会话内单调递增请求编号。
- `peer_ip (128bit)`：会话维度的一部分，和 session_id 共同定位接收端会话槽。

会话键：`peer_ip + session_id`

## 3. 接收端状态
每个会话维护：
- `max_req_id`：当前窗口上沿（最大已接收 req_id）。
- `bitmap[1024]`：最近 1024 个 req 的接收位图。

窗口规则：
- 若 `req_id > max_req_id`：前移窗口并接收。
- 若 `req_id <= max_req_id` 且在窗口内：
  - 位图已置位 => 判定为重放/重复；
  - 位图未置位 => 允许乱序接收并置位。
- 若 `req_id` 低于窗口下沿：判定重放并拒绝。

## 4. 错误语义
- 新增状态码：`FC_RUNTIME_EREPLAY`。
- 对重放/重复请求返回 ACK + 错误码，不执行内存副作用。

## 5. 发送端约束
- client 在初始化时维护 `session_id` 与 `req_seq`。
- 每次请求必须带：`session_id + req_id`。
- 切换 session 时建议重置 `req_seq`。

## 6. 当前实现范围
- 已实现运行时窗口判重（1024 深度）。
- 已实现 client 端 session_id 注入。
- 已实现 remote memory handle 绑定 session_id。

## 7. 后续增强
- session 过期与回收策略（TTL/LRU）。
- 跨进程重启后的 session 协商机制。
- req_id 跳变异常检测与告警。
