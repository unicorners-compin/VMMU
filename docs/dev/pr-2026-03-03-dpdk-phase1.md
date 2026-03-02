# PR 草稿：VMMU 纯 DPDK 改造 Phase-1（ABI 冻结 + 传输抽象起步）

## 关联 Issue
- [issues/2026-03-03-vmmu-dpdk-direct-write-phase1.md](/home/zyren/VMMU/issues/2026-03-03-vmmu-dpdk-direct-write-phase1.md)

## 变更范围
1. 冻结 `1088B` 协议线长 ABI：
   - `reg0=64B`（语义控制）
   - `reg1..reg16=1024B`（payload）
2. 增加编译期静态断言，防止线长漂移。
3. `runtime_client` 增加传输类型标记接口，为 DPDK 后端切换做准备。
4. 补全中文 issue/roadmap 留痕。

## 不包含内容
- 不包含完整 DPDK 后端收发实现（在 Phase-2）。
- 不包含最终性能结论（在 DPDK 主路径稳定后再采样）。

## 验证记录
- `runtime_client.c` 语法检查通过。
- `runtime.c` 语法检查通过。

## 提交建议（Git Flow）
1. `feat(runtime): 冻结1088B寄存器ABI并添加静态断言`
2. `feat(runtime-client): 增加传输类型标记接口，为dpdk后端预留`
3. `docs(issue): 新增dpdk直写phase-1中文issue与pr草稿`
