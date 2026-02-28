# 测试报告：repair 自动生成

## 1. 基本信息
- 日期：2026-02-28
- 分支：`feature/tcp-query-missing-ranges-v1`
- 提交：`aea0c02`
- 发送端容器：`dpdk_10`
- 接收端容器：`dpdk_11`
- UDP端口 / TCP控制端口：`39310 / 39311`

## 2. 测试参数
- payload_bytes：`1048576`
- ack_window：`64`
- duration_sec：`5`
- `FC_SINGLE_ALLOC=1`
- `FC_COMMIT_QUERY=1`
- `FC_CTRL_TCP=1`
- `FC_CTRL_REPAIR=1`
- `FC_CTRL_REPAIR_MAX_ROUNDS=3`
- 收端注入：`FC_DROP_WRITE_PCT=5`

## 3. 结果摘要
- RC：`0`
- payload throughput：`2.058 Gbps`
- commit/query soft-fail rounds：`1`
- repair chunks：`49`
- repair rounds：`3`
- fail_rounds：`1`

## 4. 判定
- 通过
