# PR：M1 Session Lock 压力验证脚本（PR3）

日期：2026-03-03  
范围：
- `scripts/m1_session_lock_stress.sh`

## 1. 背景

M1 前两步已完成：
1. `generation` 旧包语义收敛
2. `runtime` session/replay 关键路径并发保护

本 PR（PR3）目标不是再改协议或主逻辑，而是提供一个可执行、可回归、失败即停的压力验证脚本，避免“只看代码/只看编译”。

## 2. 本次新增

新增脚本：`scripts/m1_session_lock_stress.sh`

能力：
1. 循环执行快速真实链路回归（Docker + OVS）
2. 每轮自动校验：
   - `make vmmu-regression` 退出码
   - 日志失败关键字
   - 报告文件存在
   - `overall_health=PASS` 且 `fail_cases=0`
3. 一旦任一条件失败，立即停止并输出失败轮次与日志路径

## 3. 默认参数

- `LOOPS=10`
- `KEEP_ENV=1`
- 回归参数固定为轻量快速口径：
  - `PROFILES=baseline`
  - `DURATION=1`
  - `RUNS_PER_CASE=1`
  - `ACK_WINDOW=16`
  - `PAYLOAD=262144`
  - `BASELINE_PROFILE=custom`
  - `CASE_TIMEOUT_SEC=25`

## 4. 用法

```bash
cd /home/zyren/VMMU
bash scripts/m1_session_lock_stress.sh
```

指定轮次：

```bash
LOOPS=20 bash scripts/m1_session_lock_stress.sh
```

## 5. 通过标准

脚本最终输出：

```text
[m1-stress] done: pass=N/N
```

且无任何 `FAIL` 退出。

## 6. 失败关键字

默认扫描：
- `Segmentation fault`
- `PANIC`
- `FATAL`
- `ASSERT`
- `AddressSanitizer`
- `runtime_rc_`

可通过 `FAIL_PATTERNS` 环境变量覆盖。

## 7. 回滚

该 PR 为纯脚本增量，回滚仅需删除：
- `scripts/m1_session_lock_stress.sh`

不影响任何 runtime 协议与数据面逻辑。
