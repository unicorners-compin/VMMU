// (在插件 .c 文件的顶部)
#include <arpa/inet.h> // (或等效的) 用于 htons
#include <stddef.h>
#include <stdint.h>

#define PIXFMT_NV12 1
#define PIXFMT_Y_ONLY 2
#define ACTION_FORWARD 0
#define ACTION_DROP 1

struct MinimalMetadata {
    uint64_t frame_id;
    uint16_t total_chunks;
    uint16_t chunk_id;
    uint16_t width;
    uint16_t height;
    uint8_t  pixfmt;
} __attribute__((packed));

// --- 【修正版本】 ---
__attribute__((visibility("default")))
int nv12_gray_patch( // <-- 【修正 1】返回值必须是 int
    void* meta_raw, 
    size_t* image_payload_len, // (in/out)
    uint32_t chunk_id, 
    uint32_t width,
    uint32_t height,   
    uint32_t common_chunk    //  1400     Y uv     y = w * h    data = common_chunk 
) {                                             // s = chunk_id * common_chunk   e = s + data_len
    // 【修正 2】检查指针是否为 NULL
    if (!meta_raw || !image_payload_len) {
        return ACTION_DROP;
    }
        
    struct MinimalMetadata* meta = (struct MinimalMetadata*)meta_raw;
    
    // (您的核心逻辑是正确的，予以保留)
    uint64_t y_size = (uint64_t)width * (uint64_t)height;
    uint32_t y_chunks = (y_size + common_chunk - 1) / common_chunk;
    uint64_t S = (uint64_t)chunk_id * (uint64_t)common_chunk;

    if (S >= y_size) {
        return ACTION_DROP; // 纯 UV 包，丢弃
    }

    // --- 是 Y 包或跨界包 ---
    meta->total_chunks = htons((uint16_t)y_chunks);
    meta->pixfmt = PIXFMT_Y_ONLY;

    uint64_t E = S + (uint64_t)(*image_payload_len);
    
    if (E > y_size) {
        // 跨界包，计算Y数据的新长度
        uint64_t new_y_len = y_size - S; 
        
        if (new_y_len > 0) {
            // 修改包长，告诉宿主
            *image_payload_len = (size_t)new_y_len;
        } else {
            return ACTION_DROP;
        }
    }
    
    return ACTION_FORWARD; // 转发 Y 包 (或被截断的 Y 包)
}
