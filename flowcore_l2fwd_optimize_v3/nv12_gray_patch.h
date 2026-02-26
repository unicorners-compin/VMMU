#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 对单个分片 payload 做灰度化补丁（NV12）：把与 UV 区相交的那段置 0x80
// 返回值：实际被修改的字节数
typedef size_t (*fn_nv12_gray_patch)(
    uint8_t* payload, size_t payload_len,
    uint32_t chunk_id, uint32_t common_chunk,
    uint32_t y_size,  uint32_t uv_total
);

#ifdef __cplusplus
}
#endif
