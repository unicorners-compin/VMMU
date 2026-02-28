# 三模式性能对比（自动生成）

## 基本信息
- 日期：2026-02-28
- 分支：`feature/tcp-query-missing-ranges-v1`
- 提交：`7b7ea03`
- payload：`1048576`
- duration：`5s`
- ack_window：`64`
- drop_write_pct：`0`

## 结果
| mode | rc | throughput_gbps | soft_fail_rounds | repair_chunks | repair_rounds | fail_rounds |
|---|---:|---:|---:|---:|---:|---:|
| no_ack | 0 | 2.135 | 0 | 0 | 0 | 0 |
| hybrid_no_repair | 0 | 1.761 | 0 | 0 | 0 | 0 |
| hybrid_repair | 0 | 1.998 | 0 | 0 | 0 | 0 |
