# SACK 与快速重传实现说明（Issue #2 增强）

## 1. 实现目标
- 在 `write ACK` 中携带 SACK 信息，帮助发送端感知缺口。
- 在发送端基于重复 ACK 触发快速重传，减少等待 RTO。

## 2. 协议设计
- ACK 扩展写入 `1088B` 报文的 payload 区（header 后）。
- 扩展结构：
  - `type`：扩展类型（当前为 SACK）。
  - `cumulative_ack`：从 0 开始连续已收到的 chunk 上界（下一待收）。
  - `highest_seen`：已见最大 chunk。
  - `blocks[]`：离散已收区间列表。

## 3. 接收端行为
- 在 write 路径维护 bitmap。
- 当需要 ACK 时，基于 bitmap 生成 SACK 扩展并回包。
- complete 条件成立时仍保留 COMPLETE 标志。

## 4. 发送端行为
- 对窗口 ACK 或末包 ACK，解析 SACK 扩展。
- 若 `cumulative_ack` 连续 3 次不前进（dup-ack>=3），对缺口 chunk 立即重传。
- 维持原滑动窗口发送行为，快速重传作为增强路径。

## 5. 当前边界
- 当前重传触发阈值固定为 3（后续参数化）。
- 当前为单流上下文实现，后续按 session/region 维度细化统计。
