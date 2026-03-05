# PR: M0 语义防线注入测试（最小可执行版）

日期：2026-03-05  
状态：Implemented + Passed

## 1. 顾问两轮争执结论

本次先与顾问做两轮确认：

1. 第一轮（偏重安全审计）  
- 顾问建议引入大量安全事件日志与边界攻击场景。  
- 结论：对当前科研 MVP 过重，不作为本轮落地方案。

2. 第二轮（收敛到最小可执行）  
- 顾问认可“复用现有字段/脚本，不新增复杂协议与基建”。  
- 结论：采用“最小语义注入验证”策略，优先验证：
  - 旧状态不推进；
  - 重复序号不重复执行；
  - 新序号可推进。

## 2. 代码变更

### 2.1 语义防线扩展到 local/remote 两种 bridge 模式

文件：`flowcore_l2fwd_optimize_v3/vmmu_ros2_bridge.c`

- 在 `vmmu_ros2_bridge_step` 顶部统一加入 stale-state 判定：  
  `round_id <= last_state_tick` 时复用上一条有效命令。
- local 模式补齐：
  - 更新 `last_state_tick`；
  - 使用 `cmd.round_id` 作为 `cmd_seq` 防重复；
  - 维护 `last_cmd` 缓存。
- remote 模式继续使用同一最小语义规则。

### 2.2 新增最小注入测试程序

文件：`flowcore_l2fwd_optimize_v3/vmmu_ros2_semantics_test.c`

验证3个场景：
1. 同 round 重复输入：命令输出不变化。  
2. 旧 round 输入：命令输出不变化。  
3. 新 round 输入：命令输出发生刷新。

### 2.3 新增构建目标与一键脚本

文件：
- `flowcore_l2fwd_optimize_v3/Makefile`
  - 新增目标：`vmmu-ros2-semantics-test`
- `scripts/test_m0_semantics_guards.sh`
  - 一键构建 + 运行 + grep 断言

## 3. 运行方式

```bash
cd /home/zyren/VMMU
bash scripts/test_m0_semantics_guards.sh
```

## 4. 通过判定

脚本会检查以下日志行：

- `PASS: stale_state_guard_same_round`
- `PASS: stale_state_guard_older_round`
- `PASS: newer_round_refresh`
- `PASS: m0_semantics_test`

全部命中则输出 `[m0] PASS`。

## 5. 本次实测结果

实测日志：
- `/tmp/vmmu_m0_semantics_20260305_174520/vmmu_ros2_semantics_test.log`

结果：
- 4 个 PASS 行全部满足；
- 脚本输出 `[m0] PASS`。

