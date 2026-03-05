# M0 语义防线注入测试报告

日期：2026-03-05
脚本：`scripts/test_m0_semantics_guards.sh`

## 目标
验证最小语义防线是否成立（不引入复杂一致性协议）：
- stale state 不推进
- 旧/重复 round 不重复执行
- 新 round 可推进

## 结果
来源：`/tmp/vmmu_m0_semantics_20260305_174520/vmmu_ros2_semantics_test.log`

- `PASS: stale_state_guard_same_round`
- `PASS: stale_state_guard_older_round`
- `PASS: newer_round_refresh`
- `PASS: m0_semantics_test`

## 结论
当前 M0 语义防线在本地最小场景验证通过，可作为论文中“语义边界保护”实证依据。
