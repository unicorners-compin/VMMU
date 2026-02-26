#include <rte_timer.h>
#include <arpa/inet.h>

#include "flowscore_proto.h"


#define RTE_LOGTYPE_FLOWSCORE RTE_LOGTYPE_USER1

struct rte_ether_addr ports_eth_addr[RTE_MAX_ETHPORTS];
// extern uint8_t Loopback_Ipv6[16];     
struct local_fc_sid_info local_sid = {
    .total_sid_num = 2,
    .sid = {
        [0] = {0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0xcc, 0x01,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x01},
        [1] = {0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0xcc, 0x01,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x02}
    }
}; // 本地SID地址

uint8_t sid_type = 100; 
struct rte_timer fc_probe, fc2sqlite;
struct rte_mempool *probe_mbuf_pool = NULL;

struct fc_sid_info_array fc_sid_info_arr;


// int flowscore_sid_request(void) {
//     ///
//     // printf("123456\n");
//     struct rte_mbuf *mbuf = rte_pktmbuf_alloc(probe_mbuf_pool);
//     struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(mbuf, struct rte_ether_hdr *);
//     memcpy(eth_hdr->src_addr.addr_bytes, ports_eth_addr[0].addr_bytes, 6); // 设置源MAC地址
//     memset(eth_hdr->dst_addr.addr_bytes, 0xFF, 6);
//     eth_hdr->ether_type = rte_cpu_to_be_16(fc_proto_id); // 设置以太网类型为fc_proto_id
//     struct fc_sid_request *sid_req = (struct fc_sid_request *)(eth_hdr + 1);
//     memcpy(sid_req->loactor, Loopback_Ipv6, 8); // 设置SID地址
//     memset(sid_req->loactor + 8, 0, 8); // 清空后8字节
//     sid_req->loactor_netmask = 64; // 设置SID地址前缀
//     memset(sid_req->sid, 0, IPV6_ADDR_LEN * PER_FC_MAC_SID_COUNT); // 清空SID地址
//     sid_req->sid_type = 0; // 设置SID类型
//     mbuf->data_len = sizeof(struct rte_ether_hdr) + sizeof(struct fc_sid_request);
//     mbuf->pkt_len = mbuf->data_len;
//     int ret = rte_eth_tx_burst(0, 0, &mbuf, 1); // 发送数据包到端口0的队列0
//     if (ret == 1){
//         RTE_LOG(INFO, FLOWSCORE, "send success fc_probe on lcore %u\n", rte_lcore_id());
//         return 0; // 成功
//     }
//     return -1;
// }

void process_flowscore_sid_req(struct rte_mbuf *mbuf) {
    struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(mbuf, struct rte_ether_hdr *);
    memcpy(eth_hdr->dst_addr.addr_bytes, eth_hdr->src_addr.addr_bytes, 6); // 设置源MAC地址
    memcpy(eth_hdr->src_addr.addr_bytes, ports_eth_addr[0].addr_bytes, 6); // 设置源MAC地址
    struct fc_probe_hdr *sid_reply = (struct fc_probe_hdr *)(eth_hdr + 1);
    sid_reply->type = 1;
    memcpy(sid_reply->mac.addr_bytes, ports_eth_addr[0].addr_bytes, 6);
    for (int i = 0; i < local_sid.total_sid_num; i++){
        memcpy(sid_reply->sid[i].sid, sid_reply->loactor, 6);
        memcpy(sid_reply->sid[i].sid + 6, local_sid.sid[i].sid + 6, 10);
    }
    sid_reply->sid_count = local_sid.total_sid_num;
    sid_reply->sid_type = sid_type;
}

uint16_t  process_fc_reply(struct rte_mbuf *mbuf){
    struct rte_ether_hdr *eth_hdr = rte_pktmbuf_mtod(mbuf, struct rte_ether_hdr *);
    struct fc_sid_reply *sid_reply = (struct fc_sid_reply *)(eth_hdr + 1);
    int index = sid_reply->sid[0].sid[9];
    char sid_str[INET6_ADDRSTRLEN];
    inet_ntop(AF_INET6, sid_reply->sid, sid_str, sizeof(sid_str));
    if (fc_sid_info_arr.fc_sid_info[index].is_enable == false){
        RTE_LOG(INFO, FLOWSCORE, "%s fc_sid %d add success\n", sid_str, index);
        memcpy(fc_sid_info_arr.fc_sid_info[index].dest_mac.addr_bytes, sid_reply->mac.addr_bytes, 6); // 保存目的MAC地址
        for (int i; i < sid_reply->sid_count; i++){
            memcpy(fc_sid_info_arr.fc_sid_info[index].sid[i].sid, sid_reply->sid[i].sid, 16);
        }
        fc_sid_info_arr.fc_sid_info[index].sid_count = sid_reply->sid_count;
        fc_sid_info_arr.fc_sid_info[index].sid_type = sid_reply->sid_type;
        fc_sid_info_arr.fc_sid_info[index].is_enable = true;
        fc_sid_info_arr.fc_sid_info[index].timetcmp = rte_rdtsc();
        fc_sid_info_arr.total_num++;
    }
    else {
        RTE_LOG(INFO, FLOWSCORE, "%s fc_sid %d is already exist, update\n",sid_str, index);
        fc_sid_info_arr.fc_sid_info[index].dest_mac = sid_reply->mac; // 保存目的MAC地址
        // memcpy(fc_sid_info_arr.fc_sid_info[index].sid, sid_reply->sid, 16);
        for (int i; i < sid_reply->sid_count; i++){
            memcpy(fc_sid_info_arr.fc_sid_info[index].sid[i].sid, sid_reply->sid[i].sid, 16);
        }
        fc_sid_info_arr.fc_sid_info[index].sid_count = sid_reply->sid_count;
        fc_sid_info_arr.fc_sid_info[index].sid_type = sid_reply->sid_type;
        fc_sid_info_arr.fc_sid_info[index].is_enable = true;
        fc_sid_info_arr.fc_sid_info[index].timetcmp = rte_rdtsc();
        return 0; // 已经存在，返回0
    }
    
    return 0;
}

// void update_flowscore_sid_info_and_write(void ) {
//     int i;
//     uint64_t current_tsc = rte_rdtsc();
//     uint64_t tsc_hz = rte_get_tsc_hz();
//     uint64_t timeout_cycles = 200 * tsc_hz;
//     for (i = 0; i < fc_sid_info_arr.total_num; i++) {
//         if (fc_sid_info_arr.fc_sid_info[i].is_enable = false) {
//             continue; // 如果已经不可用，跳过
//         }
//         // if (current_tsc - fc_sid_info_arr.fc_sid_info[i].timetcmp > timeout_cycles) {
//         //     fc_sid_info_arr.total_num--;
//         //     fc_sid_info_arr.fc_sid_info[i].is_enable = false; // 设置为不可用
//         // }
//     }

//     // printf("准备写入数据库，检查 is_enable 状态：\n");
//     // for (uint32_t i = 0; i < fc_sid_info_arr.total_num; i++) {
//     //     printf("  条目 %u: is_enable = %d\n", i, fc_sid_info_arr.fc_sid_info[i].is_enable);
//     // }
//     write_fc_sids_to_sqlite_new(&fc_sid_info_arr);
// }

void init_fc_probe(){
    rte_eth_macaddr_get(0, &ports_eth_addr[0]);
}

// void init_fc_probe(uint16_t lcore_id){
    
//     probe_mbuf_pool = rte_pktmbuf_pool_create("probe_mbuf_pool", 4096,
// 		256, 0, 2048+128,
// 		rte_socket_id());
//     if (probe_mbuf_pool == NULL) {
//         RTE_LOG(ERR, FLOWSCORE, "Failed to create probe_mbuf_pool\n");
//         return;
//     }
//     // init_fc_sid_init_datebase();
//     // init_fc_sid_init_datebase_new();
    
//     rte_timer_init(&fc_probe);
//     rte_timer_init(&fc2sqlite);
//     uint64_t per1 = rte_get_tsc_hz() * 10;
//     uint64_t per2 = rte_get_tsc_hz() * 6;
//     int ret = rte_timer_reset(&fc_probe, per1, PERIODICAL, lcore_id, flowscore_sid_request, NULL);
//     if (ret < 0) {
//         RTE_LOG(ERR, FLOWSCORE, "Failed to reset fc_probe timer on lcore %d\n", lcore_id);
//         return;
//     }
//     RTE_LOG(INFO, FLOWSCORE, "init_fc_probe request timer set success\n");
//     ret = rte_timer_reset(&fc2sqlite, per2, PERIODICAL, lcore_id, update_flowscore_sid_info_and_write, NULL);
//     if (ret < 0) {
//         RTE_LOG(ERR, FLOWSCORE, "Failed to reset fc2sqlite timer on lcore %d\n", lcore_id);
//         return;
//     }
//     RTE_LOG(INFO, FLOWSCORE, "init_fc_probe  write sqlite timer on lcore %u\n", lcore_id);

// }