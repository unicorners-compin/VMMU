# 端到端测试报告模板（v1）

## 1. 基本信息
- 日期：
- 分支：
- 提交：
- 发送端容器：
- 接收端容器：
- UDP端口 / TCP控制端口：

## 2. 测试参数
- payload_bytes：
- ack_window：
- duration_sec / rounds：
- FC_SINGLE_ALLOC：
- FC_COMMIT_QUERY：
- FC_CTRL_TCP：
- FC_CTRL_REPAIR：
- FC_CTRL_REPAIR_MAX_ROUNDS：
- FC_DROP_WRITE_PCT（收端注入）：

## 3. 结果摘要
- RC：
- payload throughput (Gbps)：
- tx/rx pkts：
- retry split(write/commit/query)：
- commit/query soft-fail rounds：
- repair chunks：
- repair rounds：
- fail_rounds：

## 4. 判定
- 是否通过：
- 失败类型（若失败）：
  - `EINVAL / ENOTFOUND / ERANGE / EREPLAY / timeout / other`

## 5. 结论与建议
- 现象：
- 推测原因：
- 下一步动作：
