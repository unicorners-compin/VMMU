# 投稿清单（中文）

## A. 必须项（缺一不可）
- 论文问题定义明确：VMMU 是控制语义接口，不是吞吐替代协议。
- 创新点明确且可验证：云端 `read/write/commit` 直接控制多 UAV。
- 语义模型文档冻结：`spec.md`、`docs/dev/memory-model-v1.md`。
- 关键实验可复现：
  - `bash scripts/test_100_region_correctness.sh`
  - `bash scripts/test_policy_daemon_failclose.sh`
  - `bash scripts/test_m0_semantics_guards.sh`
- 能力边界实验有明确结论：
  - `docs/dev/reports/2026-03-05_165747-dpdk-vs-tcp-bulk-boundary.md`
- 实验日志可追踪：报告中包含日期、命令、判定条件、结果。
- 代码状态可追踪：使用固定 commit hash 引用。

## B. 建议项（提高中稿率）
- 增加“失败案例与修复路径”小节（体现系统研究深度）。
- 给出威胁模型：不做全局一致性，仅做 per-region 语义一致。
- 给出工业价值边界：控制面收益 vs 数据面限制。
- 对比基线：TCP/UDP/当前 VMMU 语义路径，统一口径。

## C. 提交前最后检查
- 匿名化：去组织名、去机器名、去私有路径。
- 图表一致：文字与图表结论不冲突。
- 可复现命令全部可运行。
- 附录里给出 artifact 执行时间与硬件需求。
