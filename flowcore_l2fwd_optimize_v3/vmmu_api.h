#ifndef __VMMU_API_H__
#define __VMMU_API_H__

#include <stddef.h>
#include <stdint.h>

#include "runtime_client.h"

struct fc_runtime_dpdk_transport;

/*
 * vmmu_ptr: 128-bit 统一地址语义
 * - hi: 远端标识（可映射 IPv6 高位/路由域）
 * - lo: vaddr
 */
typedef struct vmmu_ptr {
    uint64_t hi;
    uint64_t lo;
} vmmu_ptr_t;

typedef uint64_t vmmu_ipv6_token_t;

typedef struct vmmu_handle vmmu_handle_t;

typedef struct vmmu_commit_token {
    uint32_t epoch_id;
    uint32_t reserved;
} vmmu_commit_token_t;

/* 句柄管理 */
vmmu_handle_t *vmmu_open(fc_runtime_exchange_fn fn,
                         void *arg,
                         const uint8_t peer_ip[16],
                         vmmu_ipv6_token_t token64,
                         uint16_t session_id,
                         uint16_t ack_window,
                         uint32_t timeout_ms);
vmmu_handle_t *vmmu_open_dpdk(struct fc_runtime_dpdk_transport *dpdk,
                              const uint8_t peer_ip[16],
                              vmmu_ipv6_token_t token64,
                              uint16_t session_id,
                              uint16_t ack_window,
                              uint32_t timeout_ms);
void vmmu_close(vmmu_handle_t *h);
int vmmu_bind_peer(vmmu_handle_t *h, vmmu_ipv6_token_t token64, const uint8_t peer_ip[16]);

/* 生命周期 */
int vmmu_malloc(vmmu_handle_t *h, uint32_t bytes, vmmu_ptr_t *out_ptr);
int vmmu_malloc_on(vmmu_handle_t *h, vmmu_ipv6_token_t token64, uint32_t bytes, vmmu_ptr_t *out_ptr);
int vmmu_free(vmmu_handle_t *h, vmmu_ptr_t ptr);

/* 远端内存访问（上层按本地内存语义调用） */
int vmmu_store(vmmu_handle_t *h, vmmu_ptr_t ptr, uint32_t offset, const uint8_t *src, uint32_t len);
int vmmu_load(vmmu_handle_t *h, vmmu_ptr_t ptr, uint32_t offset, uint8_t *dst, uint32_t len);

/* 可选强语义边界：durable */
int vmmu_commit(vmmu_handle_t *h, vmmu_ptr_t ptr, vmmu_commit_token_t *tok);
int vmmu_wait(vmmu_handle_t *h, vmmu_ptr_t ptr, const vmmu_commit_token_t *tok, uint32_t timeout_ms);

#endif
