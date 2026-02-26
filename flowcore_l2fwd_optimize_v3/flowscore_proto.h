#ifndef  __FLOWSCORE_PROTO_H__
#define  __FLOWSCORE_PROTO_H__

#include <stdint.h>
#include <rte_ethdev.h>


#define fc_proto_id 0x88B5
#define PER_FC_MAC_SID_COUNT 20
#define TOTAL_FC_NUM 20
#define IPV6_ADDR_LEN 16

/* 
flowscore sid结构
1. 前8字节 locator

2. 第9个字节 标识改包是flowscore的sid，暂定cc
3. 第10个字节用来标识是那个flowscore的sid，从0开始以此往后加
4. 之后的字节暂定
*/
extern struct fc_sid_info_array fc_sid_info_arr;

typedef struct {
    uint8_t sid[IPV6_ADDR_LEN];
} fc_sid_t;


struct fc_probe_hdr{
    uint8_t type; // 0 request , 1 reply
    struct rte_ether_addr mac; // MAC地址
    uint8_t loactor[IPV6_ADDR_LEN]; // SID地址
    uint8_t loactor_netmask;
    uint8_t sid_count;
    fc_sid_t sid[PER_FC_MAC_SID_COUNT]; // SID地址
    uint8_t sid_type;
} __rte_packed;

struct fc_sid_request{
    struct rte_ether_addr mac; // MAC地址
    uint8_t loactor[IPV6_ADDR_LEN]; // SID地址
    uint8_t loactor_netmask;
    uint8_t sid_count;
    fc_sid_t sid[PER_FC_MAC_SID_COUNT]; // SID地址
    uint8_t sid_type;
} __rte_packed;

struct fc_sid_reply{
    struct rte_ether_addr mac; // MAC地址
    uint8_t loactor[IPV6_ADDR_LEN]; // SID地址
    uint8_t loactor_netmask;
    uint8_t sid_count;
    fc_sid_t sid[PER_FC_MAC_SID_COUNT]; // SID地址
    uint8_t sid_type;
} __rte_packed;

struct fc_sid_info{
    struct rte_ether_addr dest_mac;
    fc_sid_t sid[PER_FC_MAC_SID_COUNT];
    uint8_t sid_count;
    uint8_t sid_type;
    uint64_t timetcmp;
    bool is_enable; // 是否启用
} __rte_packed;

struct fc_sid_info_array{
    uint32_t total_num;
    struct fc_sid_info fc_sid_info[TOTAL_FC_NUM];
} __rte_packed;

// 以下结构体供fc的docker使用，用来表示fc有那些sid
struct local_fc_sid_info{
    uint32_t total_sid_num;
    fc_sid_t sid[PER_FC_MAC_SID_COUNT];
};

int flowscore_sid_request(void);
void process_flowscore_sid_req(struct rte_mbuf *mbuf);
uint16_t  process_fc_reply(struct rte_mbuf *mbuf);
void update_flowscore_sid_info_and_write(void );
void init_fc_probe();

#endif