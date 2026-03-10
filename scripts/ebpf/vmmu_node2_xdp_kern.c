#include <linux/bpf.h>
#include <linux/if_ether.h>
#include <linux/in.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/udp.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_endian.h>

struct {
    __uint(type, BPF_MAP_TYPE_XSKMAP);
    __uint(max_entries, 64);
    __type(key, __u32);
    __type(value, __u32);
} xsks_map SEC(".maps");

/* cfg_map:
 * key=0 -> custom ether type (host-order, e.g. 0x88B5)
 * key=1 -> udp port A (host-order, e.g. 9000)
 * key=2 -> udp port B (host-order, e.g. 9001)
 */
struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, 3);
    __type(key, __u32);
    __type(value, __u32);
} cfg_map SEC(".maps");

static __always_inline __u32 cfg_get(__u32 key, __u32 defv)
{
    __u32 *v = bpf_map_lookup_elem(&cfg_map, &key);
    if (!v)
        return defv;
    return *v;
}

static __always_inline int is_vmmu_udp(__u16 sport, __u16 dport)
{
    __u32 p1 = cfg_get(1, 9000u);
    __u32 p2 = cfg_get(2, 9001u);
    __u16 b1 = bpf_htons((__u16)p1);
    __u16 b2 = bpf_htons((__u16)p2);
    if (sport == b1 || sport == b2 || dport == b1 || dport == b2)
        return 1;
    return 0;
}

SEC("xdp")
int vmmu_xdp_dispatch(struct xdp_md *ctx)
{
    void *data = (void *)(long)ctx->data;
    void *data_end = (void *)(long)ctx->data_end;
    struct ethhdr *eth = data;
    __u16 h_proto;
    __u32 eth_cfg;

    if ((void *)(eth + 1) > data_end)
        return XDP_PASS;

    h_proto = eth->h_proto;
    eth_cfg = cfg_get(0, 0x88B5u);
    if (h_proto == bpf_htons((__u16)eth_cfg))
        return bpf_redirect_map(&xsks_map, ctx->rx_queue_index, XDP_PASS);

    if (h_proto == bpf_htons(ETH_P_IP)) {
        struct iphdr *iph = (void *)(eth + 1);
        struct udphdr *uh;
        __u32 ihl_len;
        if ((void *)(iph + 1) > data_end)
            return XDP_PASS;
        if (iph->protocol != IPPROTO_UDP)
            return XDP_PASS;
        ihl_len = (__u32)iph->ihl * 4u;
        uh = (void *)iph + ihl_len;
        if ((void *)(uh + 1) > data_end)
            return XDP_PASS;
        if (is_vmmu_udp(uh->source, uh->dest))
            return bpf_redirect_map(&xsks_map, ctx->rx_queue_index, XDP_PASS);
        return XDP_PASS;
    }

    if (h_proto == bpf_htons(ETH_P_IPV6)) {
        struct ipv6hdr *ip6h = (void *)(eth + 1);
        struct udphdr *uh;
        if ((void *)(ip6h + 1) > data_end)
            return XDP_PASS;
        if (ip6h->nexthdr != IPPROTO_UDP)
            return XDP_PASS;
        uh = (void *)(ip6h + 1);
        if ((void *)(uh + 1) > data_end)
            return XDP_PASS;
        if (is_vmmu_udp(uh->source, uh->dest))
            return bpf_redirect_map(&xsks_map, ctx->rx_queue_index, XDP_PASS);
        return XDP_PASS;
    }

    return XDP_PASS;
}

char _license[] SEC("license") = "GPL";
