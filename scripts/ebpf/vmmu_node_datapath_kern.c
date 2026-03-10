#include <linux/bpf.h>
#include <linux/pkt_cls.h>
#include <bpf/bpf_helpers.h>

struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, 3);
    __type(key, __u32);
    __type(value, __u64);
} vmmu_node_counters SEC(".maps");

static __always_inline void bump(__u32 key)
{
    __u64 *v = bpf_map_lookup_elem(&vmmu_node_counters, &key);
    if (v)
        __sync_fetch_and_add(v, 1);
}

SEC("xdp")
int vmmu_xdp_pass(struct xdp_md *ctx)
{
    (void)ctx;
    bump(0);
    return XDP_PASS;
}

SEC("tc_ingress")
int vmmu_tc_ingress(struct __sk_buff *skb)
{
    (void)skb;
    bump(1);
    return TC_ACT_OK;
}

SEC("tc_egress")
int vmmu_tc_egress(struct __sk_buff *skb)
{
    (void)skb;
    bump(2);
    return TC_ACT_OK;
}

char _license[] SEC("license") = "GPL";
