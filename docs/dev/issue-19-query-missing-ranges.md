# Issue #19 实现说明：TCP Query 缺块返回（v1）

## 本次实现
- 在 TCP 控制响应中新增 `missing_nr + missing[16]`。
- 每个缺块段为闭区间 `[start_chunk, end_chunk]`。
- `query` 与 `commit` 均可返回缺块段摘要，供发端后续 repair 使用。

## 设计约束
- v1 固定最多返回 16 个缺块段，超出部分截断。
- 该摘要用于“控制面调度”，不直接承载 payload 数据。

## 当前状态
- 收端 runtime 已能从 bitmap 生成缺块段。
- TCP 控制面已把缺块段回传到响应报文。
- 发端 bench 已接收扩展响应结构，后续可在 #20 直接接 repair 闭环。
