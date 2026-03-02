# VMMU `ptr` 128-bit 语义草案

## 1. 核心结论
`vmmu_ptr` 是统一内存模型的第一公民。  
上层应用只面对 `ptr`，不再区分本地内存和远端内存。

## 2. 地址模型
- `ptr.hi`：`ipv6_token_64`（64-bit 远端标识，映射到 full IPv6）
- `ptr.lo`：远端虚拟地址 `vaddr`

即：
- `ptr = (hi, lo) = (ipv6_token_64, vaddr)`

说明：
- 上层只持有 `token_64`，不直接管理完整 128-bit IPv6。
- `token_64 -> full IPv6` 映射由 `vmmu_api` 内部维护（如 `vmmu_bind_peer`）。

## 3. API 约束
- 所有访问函数以 `ptr` 作为第一地址参数：
  - `vmmu_store(ptr, off, ...)`
  - `vmmu_load(ptr, off, ...)`
  - `vmmu_commit(ptr, ...)`
  - `vmmu_free(ptr)`
- 禁止应用层直接依赖 `region/session/generation`。
- `ptr` 仅在 `vmmu_malloc` 到 `vmmu_free` 生命周期内有效。

## 4. 与当前 runtime 映射
- `vmmu_malloc` -> `remote_malloc`
- `vmmu_store`  -> `remote_write_unreliable` / `remote_write_chunk_unreliable`
- `vmmu_load`   -> `remote_read`
- `vmmu_commit` -> `tcp commit/query (+repair)`
- `vmmu_free`   -> `remote_free`

## 5. 目标语义
- 默认：高吞吐写入语义（send-complete）
- 显式：`commit/wait` 提供 durable 边界（durable-complete）
