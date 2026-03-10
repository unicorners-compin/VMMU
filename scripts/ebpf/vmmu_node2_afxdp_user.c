#define _GNU_SOURCE

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <net/if.h>
#include <linux/if_link.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/ip.h>
#include <netinet/ip6.h>
#include <netinet/udp.h>
#include <netinet/if_ether.h>

#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <bpf/xsk.h>

#define NUM_FRAMES 4096u
#define FQ_PREFILL 2048u
#define FRAME_SIZE XSK_UMEM__DEFAULT_FRAME_SIZE
#define UMEM_SIZE (NUM_FRAMES * FRAME_SIZE)
#define BATCH_SIZE 64u

#define FC_RUNTIME_MAGIC 0x46524354u
#define FC_RUNTIME_VERSION 1u
#define FC_RUNTIME_HDR_LEN 64u
#define FC_RUNTIME_OP_WRITE 2u
#define FC_RUNTIME_OP_WRITE_UNRELIABLE 5u

#define SPPV2_TILE_TABLE_SIZE 16384u
#define SPPV2_WINDOW_TABLE_SIZE 16384u
#define SPPV2_WINDOW3_TABLE_SIZE 16384u
#define SPPV2_MODE_1X1 1u
#define SPPV2_MODE_2X2 2u
#define SPPV2_MODE_3X3 3u

static volatile sig_atomic_t g_stop = 0;

struct fc_runtime_hdr_wire {
    uint32_t magic;
    uint8_t version;
    uint8_t opcode;
    uint16_t flags;
    uint32_t req_id;
    uint32_t status;
    uint8_t peer_ip[16];
    uint64_t vaddr;
    uint32_t offset;
    uint32_t size;
    uint32_t region_id;
    uint16_t generation;
    uint16_t chunk_id;
    uint16_t total_chunks;
    uint16_t data_len;
    uint16_t ack_window;
    uint16_t session_id;
} __attribute__((packed));

struct sppv2_tile_slot {
    uint8_t used;
    uint16_t session_id;
    uint32_t region_id;
    uint16_t generation;
    uint16_t chunk_id;
    uint8_t v0;
};

struct sppv2_window_slot {
    uint8_t used;
    uint8_t complete;
    uint16_t session_id;
    uint32_t region_id;
    uint16_t generation;
    uint16_t tl_chunk;
    uint8_t mask;
};

struct sppv2_window3_slot {
    uint8_t used;
    uint8_t complete;
    uint16_t session_id;
    uint32_t region_id;
    uint16_t generation;
    uint16_t tl_chunk;
};

struct app_ctx {
    const char *ifname;
    const char *obj_path;
    uint32_t queue_id;
    uint32_t ether_type;
    uint32_t udp_port_a;
    uint32_t udp_port_b;

    int ifindex;
    int prog_fd;
    int xsks_map_fd;
    int cfg_map_fd;
    struct bpf_object *obj;

    struct xsk_umem *umem;
    struct xsk_ring_prod fq;
    struct xsk_ring_cons cq;
    struct xsk_socket *xsk;
    struct xsk_ring_cons rx;
    struct xsk_ring_prod tx;
    void *umem_area;

    uint64_t pkts;
    uint64_t fwd_pkts;
    uint8_t forward_enable;
    const char *forward_ip;
    uint32_t forward_port;
    int forward_fd;
    struct sockaddr_in forward_dst;
    uint8_t sppv2_enable;
    uint32_t sppv2_mode;
    uint32_t sppv2_width_chunks;
    uint64_t sppv2_complete_1x1;
    uint64_t sppv2_sum_1x1;
    uint64_t sppv2_complete_2x2;
    uint64_t sppv2_sum_2x2;
    uint64_t sppv2_complete_3x3;
    uint64_t sppv2_sum_3x3;
    struct sppv2_tile_slot tile_tab[SPPV2_TILE_TABLE_SIZE];
    struct sppv2_window_slot win_tab[SPPV2_WINDOW_TABLE_SIZE];
    struct sppv2_window3_slot win3_tab[SPPV2_WINDOW3_TABLE_SIZE];
};

static void on_sigint(int signo)
{
    (void)signo;
    g_stop = 1;
}

static int parse_u32(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long v;
    if (!s || !out)
        return -1;
    errno = 0;
    v = strtoul(s, &end, 0);
    if (errno != 0 || !end || *end != '\0' || v > 0xffffffffu)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static int init_defaults(struct app_ctx *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->ifname = "eth1";
    ctx->obj_path = "/tmp/vmmu_node2_xdp_kern.bpf.o";
    ctx->queue_id = 0;
    ctx->ether_type = 0x88B5u;
    ctx->udp_port_a = 9000u;
    ctx->udp_port_b = 9001u;
    ctx->forward_enable = 0u;
    ctx->forward_ip = "10.88.34.2";
    ctx->forward_port = 9100u;
    ctx->forward_fd = -1;
    ctx->sppv2_enable = 1;
    ctx->sppv2_mode = SPPV2_MODE_2X2;
    ctx->sppv2_width_chunks = 64u;
    return 0;
}

static int bump_memlock_rlimit(void)
{
    struct rlimit r = {
        .rlim_cur = RLIM_INFINITY,
        .rlim_max = RLIM_INFINITY,
    };
    if (setrlimit(RLIMIT_MEMLOCK, &r) != 0)
        return -1;
    return 0;
}

static int parse_args(int argc, char **argv, struct app_ctx *ctx)
{
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ifname") == 0 && i + 1 < argc) {
            ctx->ifname = argv[++i];
        } else if (strcmp(argv[i], "--queue") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->queue_id) != 0)
                return -1;
        } else if (strcmp(argv[i], "--obj") == 0 && i + 1 < argc) {
            ctx->obj_path = argv[++i];
        } else if (strcmp(argv[i], "--ether-type") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->ether_type) != 0)
                return -1;
        } else if (strcmp(argv[i], "--udp-port-a") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->udp_port_a) != 0)
                return -1;
        } else if (strcmp(argv[i], "--udp-port-b") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->udp_port_b) != 0)
                return -1;
        } else if (strcmp(argv[i], "--forward-enable") == 0 && i + 1 < argc) {
            uint32_t v = 0;
            if (parse_u32(argv[++i], &v) != 0)
                return -1;
            ctx->forward_enable = (v != 0u) ? 1u : 0u;
        } else if (strcmp(argv[i], "--forward-ip") == 0 && i + 1 < argc) {
            ctx->forward_ip = argv[++i];
        } else if (strcmp(argv[i], "--forward-port") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->forward_port) != 0 || ctx->forward_port == 0u || ctx->forward_port > 65535u)
                return -1;
        } else if (strcmp(argv[i], "--sppv2-enable") == 0 && i + 1 < argc) {
            uint32_t v = 0;
            if (parse_u32(argv[++i], &v) != 0)
                return -1;
            ctx->sppv2_enable = (v != 0u) ? 1u : 0u;
        } else if (strcmp(argv[i], "--sppv2-mode") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->sppv2_mode) != 0 ||
                (ctx->sppv2_mode != SPPV2_MODE_1X1 &&
                 ctx->sppv2_mode != SPPV2_MODE_2X2 &&
                 ctx->sppv2_mode != SPPV2_MODE_3X3))
                return -1;
        } else if (strcmp(argv[i], "--sppv2-width-chunks") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &ctx->sppv2_width_chunks) != 0 || ctx->sppv2_width_chunks == 0u)
                return -1;
        } else {
            return -1;
        }
    }
    return 0;
}

static int setup_forward(struct app_ctx *ctx)
{
    if (!ctx || !ctx->forward_enable)
        return 0;

    memset(&ctx->forward_dst, 0, sizeof(ctx->forward_dst));
    ctx->forward_dst.sin_family = AF_INET;
    ctx->forward_dst.sin_port = htons((uint16_t)ctx->forward_port);
    if (inet_pton(AF_INET, ctx->forward_ip, &ctx->forward_dst.sin_addr) != 1)
        return -1;

    ctx->forward_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (ctx->forward_fd < 0)
        return -1;
    return 0;
}

static int setup_bpf(struct app_ctx *ctx)
{
    struct bpf_program *prog;
    uint32_t key, val;

    ctx->ifindex = if_nametoindex(ctx->ifname);
    if (ctx->ifindex == 0)
        return -1;

    ctx->obj = bpf_object__open_file(ctx->obj_path, NULL);
    if (!ctx->obj)
        return -1;
    if (bpf_object__load(ctx->obj) != 0)
        return -1;

    prog = bpf_object__find_program_by_name(ctx->obj, "vmmu_xdp_dispatch");
    if (!prog)
        return -1;
    ctx->prog_fd = bpf_program__fd(prog);
    if (ctx->prog_fd < 0)
        return -1;

    ctx->xsks_map_fd = bpf_object__find_map_fd_by_name(ctx->obj, "xsks_map");
    ctx->cfg_map_fd = bpf_object__find_map_fd_by_name(ctx->obj, "cfg_map");
    if (ctx->xsks_map_fd < 0 || ctx->cfg_map_fd < 0)
        return -1;

    if (bpf_set_link_xdp_fd(ctx->ifindex, ctx->prog_fd, XDP_FLAGS_SKB_MODE) != 0)
        return -1;

    key = 0;
    val = ctx->ether_type;
    if (bpf_map_update_elem(ctx->cfg_map_fd, &key, &val, BPF_ANY) != 0)
        return -1;
    key = 1;
    val = ctx->udp_port_a;
    if (bpf_map_update_elem(ctx->cfg_map_fd, &key, &val, BPF_ANY) != 0)
        return -1;
    key = 2;
    val = ctx->udp_port_b;
    if (bpf_map_update_elem(ctx->cfg_map_fd, &key, &val, BPF_ANY) != 0)
        return -1;

    return 0;
}

static int setup_xsk(struct app_ctx *ctx)
{
    struct xsk_umem_config ucfg;
    struct xsk_socket_config scfg;
    uint32_t idx;
    uint32_t i;
    int fd;

    ctx->umem_area = aligned_alloc(getpagesize(), UMEM_SIZE);
    if (!ctx->umem_area)
        return -1;
    memset(ctx->umem_area, 0, UMEM_SIZE);

    memset(&ucfg, 0, sizeof(ucfg));
    ucfg.fill_size = 2048;
    ucfg.comp_size = 2048;
    ucfg.frame_size = FRAME_SIZE;
    ucfg.frame_headroom = 0;
    if (xsk_umem__create(&ctx->umem, ctx->umem_area, UMEM_SIZE, &ctx->fq, &ctx->cq, &ucfg) != 0)
        return -1;

    memset(&scfg, 0, sizeof(scfg));
    scfg.rx_size = 2048;
    scfg.tx_size = 2048;
    scfg.libbpf_flags = XSK_LIBBPF_FLAGS__INHIBIT_PROG_LOAD;
    scfg.xdp_flags = XDP_FLAGS_SKB_MODE;
    scfg.bind_flags = XDP_COPY;
    if (xsk_socket__create(&ctx->xsk, ctx->ifname, ctx->queue_id, ctx->umem,
                           &ctx->rx, &ctx->tx, &scfg) != 0)
        return -1;

    fd = xsk_socket__fd(ctx->xsk);
    if (fd < 0)
        return -1;
    if (bpf_map_update_elem(ctx->xsks_map_fd, &ctx->queue_id, &fd, BPF_ANY) != 0)
        return -1;

    if (xsk_ring_prod__reserve(&ctx->fq, FQ_PREFILL, &idx) != FQ_PREFILL)
        return -1;
    for (i = 0; i < FQ_PREFILL; i++)
        *xsk_ring_prod__fill_addr(&ctx->fq, idx + i) = (uint64_t)i * FRAME_SIZE;
    xsk_ring_prod__submit(&ctx->fq, FQ_PREFILL);
    return 0;
}

static int parse_vmmu_payload(const struct app_ctx *ctx,
                              const uint8_t *pkt,
                              uint32_t pkt_len,
                              const uint8_t **payload_out,
                              uint32_t *payload_len_out)
{
    const struct ether_header *eth;
    const uint8_t *p;
    uint32_t remain;
    uint16_t et;

    if (!ctx || !pkt || pkt_len < sizeof(*eth) || !payload_out || !payload_len_out)
        return -1;

    eth = (const struct ether_header *)pkt;
    p = pkt + sizeof(*eth);
    remain = pkt_len - sizeof(*eth);
    et = ntohs(eth->ether_type);

    if (et == (uint16_t)ctx->ether_type) {
        *payload_out = p;
        *payload_len_out = remain;
        return 0;
    }

    if (et == ETHERTYPE_IP) {
        const struct ip *ip4 = (const struct ip *)p;
        const struct udphdr *uh;
        uint32_t ihl;
        uint16_t ulen;
        if (remain < sizeof(*ip4))
            return -1;
        if (ip4->ip_p != IPPROTO_UDP)
            return -1;
        ihl = (uint32_t)ip4->ip_hl * 4u;
        if (ihl < sizeof(*ip4) || remain < ihl + sizeof(*uh))
            return -1;
        uh = (const struct udphdr *)(p + ihl);
        if (ntohs(uh->uh_sport) != (uint16_t)ctx->udp_port_a &&
            ntohs(uh->uh_sport) != (uint16_t)ctx->udp_port_b &&
            ntohs(uh->uh_dport) != (uint16_t)ctx->udp_port_a &&
            ntohs(uh->uh_dport) != (uint16_t)ctx->udp_port_b)
            return -1;
        ulen = ntohs(uh->uh_ulen);
        if (ulen < sizeof(*uh) || remain < ihl + ulen)
            return -1;
        *payload_out = (const uint8_t *)(uh + 1);
        *payload_len_out = (uint32_t)(ulen - sizeof(*uh));
        return 0;
    }

    if (et == ETHERTYPE_IPV6) {
        const struct ip6_hdr *ip6 = (const struct ip6_hdr *)p;
        const struct udphdr *uh;
        uint16_t plen;
        if (remain < sizeof(*ip6))
            return -1;
        if (ip6->ip6_nxt != IPPROTO_UDP)
            return -1;
        if (remain < sizeof(*ip6) + sizeof(*uh))
            return -1;
        uh = (const struct udphdr *)(p + sizeof(*ip6));
        if (ntohs(uh->uh_sport) != (uint16_t)ctx->udp_port_a &&
            ntohs(uh->uh_sport) != (uint16_t)ctx->udp_port_b &&
            ntohs(uh->uh_dport) != (uint16_t)ctx->udp_port_a &&
            ntohs(uh->uh_dport) != (uint16_t)ctx->udp_port_b)
            return -1;
        plen = ntohs(ip6->ip6_plen);
        if (plen < sizeof(*uh) || remain < sizeof(*ip6) + plen)
            return -1;
        *payload_out = (const uint8_t *)(uh + 1);
        *payload_len_out = (uint32_t)(plen - sizeof(*uh));
        return 0;
    }

    return -1;
}

static struct sppv2_tile_slot *tile_upsert(struct app_ctx *ctx,
                                           uint16_t session_id,
                                           uint32_t region_id,
                                           uint16_t generation,
                                           uint16_t chunk_id)
{
    uint32_t i;
    uint32_t h = (uint32_t)session_id ^ region_id ^ ((uint32_t)generation << 16) ^ chunk_id;
    h %= SPPV2_TILE_TABLE_SIZE;
    for (i = 0; i < 64u; i++) {
        struct sppv2_tile_slot *s = &ctx->tile_tab[(h + i) % SPPV2_TILE_TABLE_SIZE];
        if (!s->used ||
            (s->session_id == session_id && s->region_id == region_id &&
             s->generation == generation && s->chunk_id == chunk_id)) {
            s->used = 1;
            s->session_id = session_id;
            s->region_id = region_id;
            s->generation = generation;
            s->chunk_id = chunk_id;
            return s;
        }
    }
    return &ctx->tile_tab[h];
}

static struct sppv2_window_slot *win_upsert(struct app_ctx *ctx,
                                            uint16_t session_id,
                                            uint32_t region_id,
                                            uint16_t generation,
                                            uint16_t tl_chunk)
{
    uint32_t i;
    uint32_t h = (uint32_t)session_id ^ region_id ^ ((uint32_t)generation << 16) ^ tl_chunk;
    h %= SPPV2_WINDOW_TABLE_SIZE;
    for (i = 0; i < 64u; i++) {
        struct sppv2_window_slot *s = &ctx->win_tab[(h + i) % SPPV2_WINDOW_TABLE_SIZE];
        if (!s->used ||
            (s->session_id == session_id && s->region_id == region_id &&
             s->generation == generation && s->tl_chunk == tl_chunk)) {
            if (!s->used) {
                memset(s, 0, sizeof(*s));
                s->used = 1;
                s->session_id = session_id;
                s->region_id = region_id;
                s->generation = generation;
                s->tl_chunk = tl_chunk;
            }
            return s;
        }
    }
    return &ctx->win_tab[h];
}

static struct sppv2_window3_slot *win3_upsert(struct app_ctx *ctx,
                                              uint16_t session_id,
                                              uint32_t region_id,
                                              uint16_t generation,
                                              uint16_t tl_chunk)
{
    uint32_t i;
    uint32_t h = (uint32_t)session_id ^ region_id ^ ((uint32_t)generation << 16) ^ tl_chunk;
    h %= SPPV2_WINDOW3_TABLE_SIZE;
    for (i = 0; i < 64u; i++) {
        struct sppv2_window3_slot *s = &ctx->win3_tab[(h + i) % SPPV2_WINDOW3_TABLE_SIZE];
        if (!s->used ||
            (s->session_id == session_id && s->region_id == region_id &&
             s->generation == generation && s->tl_chunk == tl_chunk)) {
            if (!s->used) {
                memset(s, 0, sizeof(*s));
                s->used = 1;
                s->session_id = session_id;
                s->region_id = region_id;
                s->generation = generation;
                s->tl_chunk = tl_chunk;
            }
            return s;
        }
    }
    return &ctx->win3_tab[h];
}

static uint8_t tile_get_v0(const struct app_ctx *ctx,
                           uint16_t session_id,
                           uint32_t region_id,
                           uint16_t generation,
                           uint16_t chunk_id,
                           int *ok)
{
    uint32_t i;
    uint32_t h = (uint32_t)session_id ^ region_id ^ ((uint32_t)generation << 16) ^ chunk_id;
    h %= SPPV2_TILE_TABLE_SIZE;
    for (i = 0; i < 64u; i++) {
        const struct sppv2_tile_slot *s = &ctx->tile_tab[(h + i) % SPPV2_TILE_TABLE_SIZE];
        if (!s->used)
            break;
        if (s->session_id == session_id && s->region_id == region_id &&
            s->generation == generation && s->chunk_id == chunk_id) {
            *ok = 1;
            return s->v0;
        }
    }
    *ok = 0;
    return 0;
}

static void sppv2_process_packet(struct app_ctx *ctx, const uint8_t *pkt, uint32_t pkt_len)
{
    const uint8_t *payload;
    uint32_t payload_len;
    const struct fc_runtime_hdr_wire *h;
    struct sppv2_tile_slot *tile;
    uint32_t width, row, col;
    uint16_t tl_list[4];
    uint8_t bit_list[4];
    uint32_t nlist = 0;
    uint32_t i;

    if (!ctx || !ctx->sppv2_enable)
        return;
    if (parse_vmmu_payload(ctx, pkt, pkt_len, &payload, &payload_len) != 0)
        return;
    if (payload_len < FC_RUNTIME_HDR_LEN)
        return;

    h = (const struct fc_runtime_hdr_wire *)payload;
    if (h->magic != FC_RUNTIME_MAGIC || h->version != FC_RUNTIME_VERSION)
        return;
    if (h->opcode != FC_RUNTIME_OP_WRITE && h->opcode != FC_RUNTIME_OP_WRITE_UNRELIABLE)
        return;
    if (h->total_chunks == 0u || h->chunk_id >= h->total_chunks)
        return;

    tile = tile_upsert(ctx, h->session_id, h->region_id, h->generation, h->chunk_id);
    if (!tile)
        return;
    tile->v0 = (payload_len > FC_RUNTIME_HDR_LEN) ? payload[FC_RUNTIME_HDR_LEN] : 0u;

    if (ctx->sppv2_mode == SPPV2_MODE_1X1) {
        ctx->sppv2_complete_1x1++;
        ctx->sppv2_sum_1x1 += (uint64_t)tile->v0;
        return;
    }

    width = ctx->sppv2_width_chunks;
    row = h->chunk_id / width;
    col = h->chunk_id % width;

    if (ctx->sppv2_mode == SPPV2_MODE_3X3) {
        int dr;
        int dc;
        for (dr = -2; dr <= 0; dr++) {
            for (dc = -2; dc <= 0; dc++) {
                int tl_row = (int)row + dr;
                int tl_col = (int)col + dc;
                struct sppv2_window3_slot *w3;
                uint32_t tr, tc;
                int all_ok = 1;
                uint64_t sum = 0;

                if (tl_row < 0 || tl_col < 0)
                    continue;
                if ((uint32_t)(tl_col + 2) >= width)
                    continue;
                if ((uint32_t)(tl_row + 2) >= ((h->total_chunks + width - 1u) / width))
                    continue;
                if (((uint32_t)tl_row * width + (uint32_t)tl_col + 2u * width + 2u) >= h->total_chunks)
                    continue;

                w3 = win3_upsert(ctx, h->session_id, h->region_id, h->generation,
                                 (uint16_t)((uint32_t)tl_row * width + (uint32_t)tl_col));
                if (!w3 || w3->complete)
                    continue;

                for (tr = 0; tr < 3u && all_ok; tr++) {
                    for (tc = 0; tc < 3u; tc++) {
                        uint16_t cid = (uint16_t)((uint32_t)tl_row * width + (uint32_t)tl_col + tr * width + tc);
                        int ok;
                        uint8_t v = tile_get_v0(ctx, h->session_id, h->region_id, h->generation, cid, &ok);
                        if (!ok) {
                            all_ok = 0;
                            break;
                        }
                        sum += (uint64_t)v;
                    }
                }
                if (all_ok) {
                    w3->complete = 1u;
                    ctx->sppv2_complete_3x3++;
                    ctx->sppv2_sum_3x3 += sum;
                }
            }
        }
        return;
    }

    if (col + 1u < width && h->chunk_id + width + 1u < h->total_chunks) {
        tl_list[nlist] = h->chunk_id;
        bit_list[nlist++] = 1u;
    }
    if (row > 0u && col + 1u < width) {
        uint16_t tl = (uint16_t)(h->chunk_id - width);
        if ((uint32_t)tl + width + 1u < h->total_chunks) {
            tl_list[nlist] = tl;
            bit_list[nlist++] = 4u;
        }
    }
    if (col > 0u && h->chunk_id + width < h->total_chunks) {
        uint16_t tl = (uint16_t)(h->chunk_id - 1u);
        if ((uint32_t)tl + width + 1u < h->total_chunks) {
            tl_list[nlist] = tl;
            bit_list[nlist++] = 2u;
        }
    }
    if (row > 0u && col > 0u) {
        uint16_t tl = (uint16_t)(h->chunk_id - width - 1u);
        if ((uint32_t)tl + width + 1u < h->total_chunks) {
            tl_list[nlist] = tl;
            bit_list[nlist++] = 8u;
        }
    }

    for (i = 0; i < nlist; i++) {
        struct sppv2_window_slot *w = win_upsert(ctx, h->session_id, h->region_id, h->generation, tl_list[i]);
        if (!w)
            continue;
        w->mask |= bit_list[i];
        if (!w->complete && w->mask == 0x0fu) {
            uint16_t tl = w->tl_chunk;
            int ok0, ok1, ok2, ok3;
            uint8_t v0 = tile_get_v0(ctx, h->session_id, h->region_id, h->generation, tl, &ok0);
            uint8_t v1 = tile_get_v0(ctx, h->session_id, h->region_id, h->generation, (uint16_t)(tl + 1u), &ok1);
            uint8_t v2 = tile_get_v0(ctx, h->session_id, h->region_id, h->generation, (uint16_t)(tl + width), &ok2);
            uint8_t v3 = tile_get_v0(ctx, h->session_id, h->region_id, h->generation, (uint16_t)(tl + width + 1u), &ok3);
            if (ok0 && ok1 && ok2 && ok3)
                ctx->sppv2_sum_2x2 += (uint64_t)v0 + (uint64_t)v1 + (uint64_t)v2 + (uint64_t)v3;
            ctx->sppv2_complete_2x2++;
            w->complete = 1u;
        }
    }
}

static void maybe_forward_vmmu_packet(struct app_ctx *ctx, const uint8_t *pkt, uint32_t pkt_len)
{
    const uint8_t *payload;
    uint32_t payload_len;
    const struct fc_runtime_hdr_wire *h;
    uint8_t *out;
    uint32_t i;

    if (!ctx || !ctx->forward_enable || ctx->forward_fd < 0)
        return;
    if (parse_vmmu_payload(ctx, pkt, pkt_len, &payload, &payload_len) != 0)
        return;
    if (payload_len < FC_RUNTIME_HDR_LEN)
        return;

    h = (const struct fc_runtime_hdr_wire *)payload;
    if (h->magic != FC_RUNTIME_MAGIC || h->version != FC_RUNTIME_VERSION)
        return;
    if (h->opcode != FC_RUNTIME_OP_WRITE && h->opcode != FC_RUNTIME_OP_WRITE_UNRELIABLE)
        return;

    out = malloc(payload_len);
    if (!out)
        return;
    memcpy(out, payload, payload_len);

    for (i = FC_RUNTIME_HDR_LEN; i < payload_len; i++)
        out[i] = (uint8_t)(255u - out[i]);

    if (sendto(ctx->forward_fd, out, payload_len, 0,
               (const struct sockaddr *)&ctx->forward_dst, sizeof(ctx->forward_dst)) >= 0)
        ctx->fwd_pkts++;
    free(out);
}

static int run_loop(struct app_ctx *ctx)
{
    struct pollfd pfd;
    uint64_t last_print = 0;

    pfd.fd = xsk_socket__fd(ctx->xsk);
    pfd.events = POLLIN;

    while (!g_stop) {
        uint32_t idx_rx = 0, idx_fq = 0;
        uint32_t n, i;
        struct xdp_desc descs[BATCH_SIZE];

        n = xsk_ring_cons__peek(&ctx->rx, BATCH_SIZE, &idx_rx);
        if (n == 0) {
            (void)poll(&pfd, 1, 1000);
        } else {
            for (i = 0; i < n; i++) {
                uint8_t *pkt;
                descs[i] = *xsk_ring_cons__rx_desc(&ctx->rx, idx_rx + i);
                pkt = xsk_umem__get_data(ctx->umem_area, descs[i].addr);
                sppv2_process_packet(ctx, pkt, descs[i].len);
                maybe_forward_vmmu_packet(ctx, pkt, descs[i].len);
            }
            xsk_ring_cons__release(&ctx->rx, n);

            while (xsk_ring_prod__reserve(&ctx->fq, n, &idx_fq) != n)
                usleep(50);
            for (i = 0; i < n; i++)
                *xsk_ring_prod__fill_addr(&ctx->fq, idx_fq + i) = descs[i].addr;
            xsk_ring_prod__submit(&ctx->fq, n);
            ctx->pkts += n;
        }

        {
            uint64_t now = (uint64_t)time(NULL);
            if (now != last_print) {
                last_print = now;
                if ((now % 2u) == 0u) {
                    printf("afxdp if=%s q=%u pkts=%" PRIu64
                           " fwd=%" PRIu64
                           " sppv2_mode=%u"
                           " sppv2_2x2=%" PRIu64 " sppv2_sum=%" PRIu64
                           " spp1=%" PRIu64 "/%" PRIu64
                           " spp2=%" PRIu64 "/%" PRIu64
                           " spp3=%" PRIu64 "/%" PRIu64 "\n",
                           ctx->ifname, ctx->queue_id, ctx->pkts,
                           ctx->fwd_pkts,
                           ctx->sppv2_mode,
                           ctx->sppv2_complete_2x2, ctx->sppv2_sum_2x2,
                           ctx->sppv2_complete_1x1, ctx->sppv2_sum_1x1,
                           ctx->sppv2_complete_2x2, ctx->sppv2_sum_2x2,
                           ctx->sppv2_complete_3x3, ctx->sppv2_sum_3x3);
                    fflush(stdout);
                }
            }
        }
    }
    return 0;
}

static void cleanup(struct app_ctx *ctx)
{
    if (ctx->xsk)
        xsk_socket__delete(ctx->xsk);
    if (ctx->umem)
        xsk_umem__delete(ctx->umem);
    if (ctx->ifindex > 0)
        (void)bpf_set_link_xdp_fd(ctx->ifindex, -1, XDP_FLAGS_SKB_MODE);
    if (ctx->obj)
        bpf_object__close(ctx->obj);
    if (ctx->forward_fd >= 0)
        close(ctx->forward_fd);
    free(ctx->umem_area);
}

int main(int argc, char **argv)
{
    struct app_ctx ctx;

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);

    init_defaults(&ctx);
    (void)bump_memlock_rlimit();

    if (parse_args(argc, argv, &ctx) != 0) {
        fprintf(stderr,
                "usage: %s [--ifname eth1] [--queue 0] [--obj /tmp/vmmu_node2_xdp_kern.bpf.o] "
                "[--ether-type 0x88B5] [--udp-port-a 9000] [--udp-port-b 9001] "
                "[--forward-enable 0] [--forward-ip 10.88.34.2] [--forward-port 9100] "
                "[--sppv2-enable 1] [--sppv2-mode 2] [--sppv2-width-chunks 64]\n",
                argv[0]);
        return 2;
    }

    if (setup_bpf(&ctx) != 0) {
        fprintf(stderr, "FAIL: setup_bpf\n");
        cleanup(&ctx);
        return 3;
    }
    if (setup_xsk(&ctx) != 0) {
        fprintf(stderr, "FAIL: setup_xsk\n");
        cleanup(&ctx);
        return 4;
    }
    if (setup_forward(&ctx) != 0) {
        fprintf(stderr, "FAIL: setup_forward\n");
        cleanup(&ctx);
        return 5;
    }

    run_loop(&ctx);
    cleanup(&ctx);
    return 0;
}
