#ifndef __SRV6_H__
#define __SRV6_H__

#include <netinet/in.h>

#include <stdint.h>

#define IPV6_ADDR_LEN 16

struct srh_hdr {
    uint8_t  next_hdr;      /**< 下一个头部协议类型 */
    uint8_t  hdr_ext_len;   /**< 扩展头长度 (单位是8字节, 不含前8字节) */
    uint8_t  type;          /**< 路由类型 (对于SRH, 固定为4) */
    uint8_t  segments_left; /**< 剩余段数量, 指向当前活动段 */
    uint8_t  last_entry;    /**< 段列表中最后一个元素的索引 */
    uint8_t  flags;         /**< 8位标志位 */
    uint16_t tag;           /**< 16位标签，用于数据包分类 */
    
    /**
     * 后面紧跟着段列表(Segment List)，这是一个柔性数组成员，
     * 表示一个或多个128位的IPv6地址。
     */
    struct in6_addr segments[]; 
};


int get_SRv6_data_seg_left(struct rte_mbuf *m, uint8_t **data, uint8_t *seg_left);
void change_SRv6_seg_left(struct rte_mbuf *m, uint8_t seg_left);
int change_SRv6_pkt_len(struct rte_mbuf *m, uint16_t new_data_len);

#endif