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

#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <bpf/xsk.h>

#define NUM_FRAMES 4096u
#define FQ_PREFILL 2048u
#define FRAME_SIZE XSK_UMEM__DEFAULT_FRAME_SIZE
#define UMEM_SIZE (NUM_FRAMES * FRAME_SIZE)
#define BATCH_SIZE 64u

static volatile sig_atomic_t g_stop = 0;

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
        } else {
            return -1;
        }
    }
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
    if (xsk_umem__create(&ctx->umem, ctx->umem_area, UMEM_SIZE, &ctx->fq, &ctx->cq, &ucfg) != 0) {
        fprintf(stderr, "xsk_umem__create errno=%d (%s)\n", errno, strerror(errno));
        return -1;
    }

    memset(&scfg, 0, sizeof(scfg));
    scfg.rx_size = 2048;
    scfg.tx_size = 2048;
    scfg.libbpf_flags = XSK_LIBBPF_FLAGS__INHIBIT_PROG_LOAD;
    scfg.xdp_flags = XDP_FLAGS_SKB_MODE;
    scfg.bind_flags = XDP_COPY;
    if (xsk_socket__create(&ctx->xsk, ctx->ifname, ctx->queue_id, ctx->umem,
                           &ctx->rx, &ctx->tx, &scfg) != 0) {
        fprintf(stderr, "xsk_socket__create errno=%d (%s)\n", errno, strerror(errno));
        return -1;
    }

    fd = xsk_socket__fd(ctx->xsk);
    if (fd < 0)
        return -1;
    if (bpf_map_update_elem(ctx->xsks_map_fd, &ctx->queue_id, &fd, BPF_ANY) != 0) {
        fprintf(stderr, "bpf_map_update_elem(xsks_map) errno=%d (%s)\n", errno, strerror(errno));
        return -1;
    }

    if (xsk_ring_prod__reserve(&ctx->fq, FQ_PREFILL, &idx) != FQ_PREFILL)
        return -1;
    for (i = 0; i < FQ_PREFILL; i++)
        *xsk_ring_prod__fill_addr(&ctx->fq, idx + i) = (uint64_t)i * FRAME_SIZE;
    xsk_ring_prod__submit(&ctx->fq, FQ_PREFILL);
    return 0;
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
            for (i = 0; i < n; i++)
                descs[i] = *xsk_ring_cons__rx_desc(&ctx->rx, idx_rx + i);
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
                    printf("afxdp if=%s q=%u pkts=%" PRIu64 "\n",
                           ctx->ifname, ctx->queue_id, ctx->pkts);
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
                "[--ether-type 0x88B5] [--udp-port-a 9000] [--udp-port-b 9001]\n",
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
    run_loop(&ctx);
    cleanup(&ctx);
    return 0;
}
