
#include <rte_ether.h>
#include <rte_ethdev.h>

#include "srv6.h"


// return data_len
int get_SRv6_data_seg_left(struct rte_mbuf *m, uint8_t **data, uint8_t *seg_left){
	void *current_ptr;
    int srh_total_len;
    int ipv4_hdr_len;

    struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    
    struct rte_ipv6_hdr *ipv6_hdr = (struct rte_ipv6_hdr *)(eth_hdr + 1);
    struct srh_hdr *srh = (struct srh_hdr *)(ipv6_hdr + 1);

    srh_total_len = (srh->hdr_ext_len + 1) * 8;
    *seg_left = srh->segments_left;
    current_ptr = (uint8_t *)srh + srh_total_len;
    struct rte_ipv4_hdr *ipv4_hdr = (struct rte_ipv4_hdr *)current_ptr;

    ipv4_hdr_len = (ipv4_hdr->ihl & 0x0F) * 4;

    current_ptr = (uint8_t *)ipv4_hdr + ipv4_hdr_len;
    struct rte_udp_hdr *udp_hdr = (struct rte_udp_hdr *)current_ptr;
    current_ptr = (uint8_t *)udp_hdr + sizeof(struct rte_udp_hdr);

    // --- 最终结果 ---
    *data = (uint8_t *)current_ptr; // 通过输出参数返回数据指针
    
    // 计算数据负载的长度
    int payload_len = rte_pktmbuf_data_len(m) - 
                      (sizeof(struct rte_ether_hdr) + 
                       sizeof(struct rte_ipv6_hdr) + 
                       srh_total_len + 
                       ipv4_hdr_len + 
                       sizeof(struct rte_udp_hdr));
    // if(payload_len<=0)
    // {
    //     printf("DBG payload_len=%d\n", payload_len);
    //     printf("pkt_len=%d head_len=%d \n",rte_pktmbuf_data_len(m),sizeof(struct rte_ether_hdr) + 
    //                    sizeof(struct rte_ipv6_hdr) + 
    //                    srh_total_len + 
    //                    ipv4_hdr_len + 
    //                    sizeof(struct rte_udp_hdr));
    //     for(int i=0;i<rte_pktmbuf_data_len(m)+50;i++)
    //     {
    //         printf("%02x ",*((uint8_t *)rte_pktmbuf_mtod(m, uint8_t *)+i));
    //     }
    //     printf("\n");
    // }
    // printf("DBG payload_len=%d\n", payload_len);
    return payload_len; // 返回数据负载的长度
}

void change_SRv6_seg_left(struct rte_mbuf *m, uint8_t seg_left){
    struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    
    struct rte_ipv6_hdr *ipv6_hdr = (struct rte_ipv6_hdr *)(eth_hdr + 1);
    struct srh_hdr *srh = (struct srh_hdr *)(ipv6_hdr + 1);
    srh->segments_left = seg_left;
    memcpy(ipv6_hdr->dst_addr, srh->segments[srh->segments_left].s6_addr, IPV6_ADDR_LEN);
}

int change_SRv6_pkt_len(struct rte_mbuf *m, uint16_t new_data_len)
{
    struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    struct rte_ipv6_hdr *ipv6_hdr = (struct rte_ipv6_hdr *)(eth_hdr + 1);
    if (ipv6_hdr->proto != IPPROTO_ROUTING) {
        fprintf(stderr, "错误: 不是一个 SRv6 数据包 (Next Header != 43)\n");
        return -1;
    }
    struct srh_hdr *srh = (struct srh_hdr *)(ipv6_hdr + 1);
    int srh_total_len = (srh->hdr_ext_len + 1) * 8;

    // Inner L3
    void *current_ptr = (uint8_t *)srh + srh_total_len;
    struct rte_ipv4_hdr *ipv4_hdr = (struct rte_ipv4_hdr *)current_ptr;
    int ipv4_hdr_len = (ipv4_hdr->ihl & 0x0F) * 4;

    // Inner L4
    current_ptr = (uint8_t *)ipv4_hdr + ipv4_hdr_len;
    struct rte_udp_hdr *udp_hdr = (struct rte_udp_hdr *)current_ptr;


    // --- 2. 计算旧的和新的总长度 ---

    // 计算所有协议头的总长度
    uint16_t all_headers_len = sizeof(struct rte_ether_hdr) +
                               sizeof(struct rte_ipv6_hdr) +
                               srh_total_len +
                               ipv4_hdr_len +
                               sizeof(struct rte_udp_hdr);

    // 计算新的数据包总长度
    uint16_t new_pkt_len = all_headers_len + new_data_len;
    
    // 获取旧的数据包总长度
    uint16_t old_pkt_len = rte_pktmbuf_pkt_len(m);
    
    // printf("DBG old_pkt_len=%u all_headers_len=%u new_pkt_len=%u\n",
    //    rte_pktmbuf_pkt_len(m),
    //    all_headers_len,
    //    all_headers_len + new_data_len);

    // --- 3. 调整 mbuf 的数据区大小 ---
    
    if (new_pkt_len > old_pkt_len             ) {
        // 新长度更大，需要追加空间
        uint16_t len_to_add = new_pkt_len - old_pkt_len;
        if (rte_pktmbuf_append(m, len_to_add) == NULL) {
            fprintf(stderr, "错误: mbuf尾部空间不足，无法增加长度\n");
            return -2; // No room
        }
    } else if (new_pkt_len < old_pkt_len) {
        // 新长度更小，需要裁剪掉多余部分
        uint16_t len_to_trim = old_pkt_len - new_pkt_len;
        if (rte_pktmbuf_trim(m, len_to_trim) != 0) {
            fprintf(stderr, "错误: 裁剪mbuf失败\n");
            return -3; // Trim failed
        }
    }
    // 如果长度不变，则什么也不做


    // --- 4. 逐层更新协议头中的长度字段 ---

    // a. 更新UDP头的长度
    // UDP长度 = UDP头(8字节) + 数据负载长度
    udp_hdr->dgram_len = rte_cpu_to_be_16(sizeof(struct rte_udp_hdr) + new_data_len);

    // b. 更新内层IPv4头的总长度
    // IPv4总长度 = IPv4头长度 + UDP头长度 + 数据负载长度
    ipv4_hdr->total_length = rte_cpu_to_be_16(ipv4_hdr_len + sizeof(struct rte_udp_hdr) + new_data_len);

    // c. 更新外层IPv6头的负载长度
    // IPv6负载长度 = SRH长度 + IPv4总长度 (即 IPv4头 + UDP头 + 数据)
    ipv6_hdr->payload_len = rte_cpu_to_be_16(srh_total_len + rte_be_to_cpu_16(ipv4_hdr->total_length));


    // --- 5. 提示用户需要重新计算校验和 ---
    // 因为我们修改了L3/L4的头部和数据长度，所有相关的校验和都已失效。
    // 在实际应用中，需要清零校验和字段，并设置mbuf的硬件卸载标志位，
    // 或者手动重新计算。
    udp_hdr->dgram_cksum = 0;
    ipv4_hdr->hdr_checksum = 0;
    ipv4_hdr->hdr_checksum = rte_ipv4_cksum(ipv4_hdr);

    return 0; // 成功
}


