# 多基站接力遥控最小验证报告

日期：2026-03-05
脚本：`scripts/run_multi_bs_handover_demo.sh`
日志：`/tmp/vmmu_multi_bs_handover/multi_bs_handover_20260305_175554.log`

## 实验目标
验证“基站A -> 基站B”交接时，是否满足：
1. 交接前，非活动基站写入被拒绝。
2. 交接后，旧活动基站写入被拒绝。
3. 交接后，新活动基站写入生效。

## 实验口径
- 使用 VMMU 语义内存模型（`read/write/commit/wait`）
- 使用最小租约字段：`active_writer_id + lease_epoch`
- 命令字段：`writer_id + lease_epoch + cmd_seq`

## 结果
- `METRIC reject_before_handover=1`
- `METRIC reject_after_handover=1`
- `METRIC final_writer=2 final_epoch=2 final_seq=1`
- `PASS: multi_bs_handover`

## 结论
“多基站接力遥控”在最小语义模型下可成立：
- 非活动基站无法继续写入；
- 切换后新活动基站可接管控制命令；
- 可作为论文中“系统能力扩展示例”而非仅工程优化。
