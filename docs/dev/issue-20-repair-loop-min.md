# Issue #20 最小实现：控制面 repair 闭环

## 目标
在不增加协议复杂度的前提下，先跑通最小闭环：

`query -> missing ranges -> retransmit -> query`

## 本次实现
- 新增环境变量：`FC_CTRL_REPAIR=1`
- 仅在 `FC_CTRL_TCP=1 && FC_COMMIT_QUERY=1` 时生效
- 若 query 返回 `missing_nr > 0`：
  - 按 ranges 逐 chunk 调用 `remote_write_chunk_unreliable`
  - 立即再发一次 query 复查
  - 复查仍有缺块则返回 `ERANGE`

## 设计取舍
- 不引入并行 repair 队列
- 不引入复杂重试退避
- 不修改数据面包格式

## 下一步
- 将复查失败场景纳入测试矩阵（丢包注入）
- 增加 repair 次数上限与统计归档

## 本轮验证（软件丢包注入）
- 收端增加 `FC_DROP_WRITE_PCT`（仅对 `WRITE_UNRELIABLE` 生效）
- 场景：`FC_DROP_WRITE_PCT=2`，5 秒压测
  - 无 repair：`RC=0`，吞吐约 `1.733 Gbps`
  - 开 repair：`RC=0`，吞吐约 `1.906 Gbps`，`repair chunks=594`
- 结论：最小闭环在可控丢包下可触发并工作，且可见修复行为统计。
