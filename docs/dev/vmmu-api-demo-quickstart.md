# vmmu_api Demo 快速验证（零网络依赖）

本 demo 使用“内存回环 mock exchange”验证 `vmmu_api` 闭环语义，不依赖 Docker/OVS/真实 UDP/TCP 网络。

## 1. 编译

```bash
cd /home/zyren/VMMU/flowcore_l2fwd_optimize_v3
make vmmu-api-demo -j4
```

## 2. 运行

```bash
cd /home/zyren/VMMU/flowcore_l2fwd_optimize_v3
./vmmu-api-demo 4096
```

期望输出包含：

```text
PASS: bytes=4096 epoch=...
```

## 3. 调用顺序（闭环）

`vmmu_open -> vmmu_malloc -> vmmu_store -> vmmu_commit -> vmmu_wait -> vmmu_load -> vmmu_free -> vmmu_close`

其中 `ptr.hi` 是 `ipv6_token_64`，由 `vmmu_open/vmmu_bind_peer` 绑定到 full IPv6。

## 4. 常见误区

1. `vmmu_ptr` 不是本地可解引用指针，只能通过 `vmmu_store/vmmu_load` 访问。
2. `vmmu_wait` 需要超时参数，避免无限阻塞。
3. `vmmu_load` 内部已做分段读取，调用方不需要按 `FC_RUNTIME_DATA_MAX` 手动切片。
