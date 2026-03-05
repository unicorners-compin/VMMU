#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_byteorder.h>
#include <rte_ether.h>
#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>

#include "runtime.h"
#include "runtime_client.h"
#include "runtime_dpdk_transport.h"
#include "vmmu_api.h"
#include "vmmu_ros2_bridge.h"

#define VMMU_BRIDGE_MAX_UAV 512u

enum bridge_mode {
    BRIDGE_MODE_NONE = 0,
    BRIDGE_MODE_LOCAL = 1,
    BRIDGE_MODE_REMOTE_DPDK = 2,
};

typedef struct bridge_uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    double lat;
    double lon;
    double alt;
    double vx;
    double vy;
    double vz;
    float battery;
} bridge_uav_state_t;

typedef struct bridge_uav_cmd {
    uint32_t uav_id;
    uint32_t round_id;
    double target_lat;
    double target_lon;
    double target_alt;
    float priority;
} bridge_uav_cmd_t;

typedef struct bridge_uav_slot {
    uint8_t used;
    uint32_t uav_id;

    /* local mode */
    vmmu_ptr_t state_ptr;
    vmmu_ptr_t cmd_ptr;

    /* remote mode */
    struct fc_runtime_remote_mem state_mem;
    struct fc_runtime_remote_mem cmd_mem;
    uint8_t has_remote;

    /* minimal semantics guards */
    uint32_t last_state_tick;
    uint32_t last_cmd_seq;
    uint8_t last_cmd_valid;
    bridge_uav_cmd_t last_cmd;
} bridge_uav_slot_t;

typedef struct bridge_ctx {
    uint8_t inited;
    uint8_t mode;

    uint32_t max_uav;
    vmmu_handle_t *h;

    struct fc_runtime_client client;
    struct fc_runtime_dpdk_transport dpdk;
    struct rte_mempool *dpdk_mp;
    uint16_t dpdk_port;
    uint16_t dpdk_rxq;
    uint16_t dpdk_txq;

    bridge_uav_slot_t slots[VMMU_BRIDGE_MAX_UAV];
} bridge_ctx_t;

static bridge_ctx_t g_ctx;

static int mock_exchange(const uint8_t *tx_payload,
                         uint16_t tx_len,
                         uint8_t *rx_payload,
                         uint16_t *rx_len,
                         uint32_t timeout_ms,
                         void *arg)
{
    uint8_t tmp[FC_RUNTIME_PAYLOAD_LEN];
    int should_reply;
    (void)timeout_ms;
    (void)arg;

    if (!tx_payload || !rx_payload || !rx_len || tx_len != FC_RUNTIME_PAYLOAD_LEN) {
        return -1;
    }
    memcpy(tmp, tx_payload, FC_RUNTIME_PAYLOAD_LEN);
    if (!fc_runtime_is_packet(tmp, FC_RUNTIME_PAYLOAD_LEN)) {
        return -1;
    }
    should_reply = fc_runtime_handle(tmp, FC_RUNTIME_PAYLOAD_LEN);
    if (should_reply) {
        memcpy(rx_payload, tmp, FC_RUNTIME_PAYLOAD_LEN);
        *rx_len = FC_RUNTIME_PAYLOAD_LEN;
    } else {
        *rx_len = 0;
    }
    return 0;
}

static int parse_u16_env(const char *name, uint16_t *out, uint16_t defval)
{
    const char *v = getenv(name);
    char *end = NULL;
    unsigned long n;
    if (!out) {
        return -1;
    }
    if (!v || v[0] == '\0') {
        *out = defval;
        return 0;
    }
    n = strtoul(v, &end, 0);
    if (!end || *end != '\0' || n > 0xffffu) {
        return -1;
    }
    *out = (uint16_t)n;
    return 0;
}

static int parse_mac_env(const char *name, struct rte_ether_addr *out)
{
    const char *v = getenv(name);
    if (!v || v[0] == '\0' || !out) {
        return -1;
    }
    return rte_ether_unformat_addr(v, out);
}

static int build_eal_argv(char **base,
                          int base_argc,
                          const char *extra,
                          char **out_argv,
                          int out_max,
                          char **extra_buf_out)
{
    int argc = 0;
    char *tok;
    char *save = NULL;
    char *dup = NULL;

    if (!base || !out_argv || out_max <= 0) {
        return -1;
    }
    for (int i = 0; i < base_argc && argc < out_max; i++) {
        out_argv[argc++] = base[i];
    }
    if (!extra || extra[0] == '\0') {
        if (extra_buf_out) {
            *extra_buf_out = NULL;
        }
        return argc;
    }
    dup = strdup(extra);
    if (!dup) {
        return -1;
    }
    tok = strtok_r(dup, " \t", &save);
    while (tok) {
        if (argc >= out_max) {
            free(dup);
            return -1;
        }
        out_argv[argc++] = tok;
        tok = strtok_r(NULL, " \t", &save);
    }
    if (extra_buf_out) {
        *extra_buf_out = dup;
    } else {
        free(dup);
    }
    return argc;
}

static int ensure_eal(int with_no_pci)
{
    static int eal_ready = 0;
    static int eal_no_pci = 0;
    char lcore_arg[16];
    char *lcore_env;
    char *base_with_no_pci[] = {
        "vmmu-ros2-bridge",
        "--no-huge",
        "--no-pci",
        "--no-shconf",
        "--no-telemetry",
        "-l",
        lcore_arg,
        "-n",
        "1",
    };
    char *base_default[] = {
        "vmmu-ros2-bridge",
        "--no-huge",
        "--no-shconf",
        "--no-telemetry",
        "-l",
        lcore_arg,
        "-n",
        "1",
    };
    char **base = with_no_pci ? base_with_no_pci : base_default;
    int base_argc = with_no_pci
        ? (int)(sizeof(base_with_no_pci) / sizeof(base_with_no_pci[0]))
        : (int)(sizeof(base_default) / sizeof(base_default[0]));
    char *argv_buf[64];
    char *extra_dup = NULL;
    const char *extra = getenv("VMMU_DPDK_EAL_ARGS");
    int argc;

    if (eal_ready) {
        if (with_no_pci != eal_no_pci) {
            return -1;
        }
        return 0;
    }

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0') {
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    } else {
        snprintf(lcore_arg, sizeof(lcore_arg), "1");
    }

    argc = build_eal_argv(base, base_argc, extra, argv_buf, 64, &extra_dup);
    if (argc < 0) {
        return -1;
    }
    if (rte_eal_init(argc, argv_buf) < 0) {
        free(extra_dup);
        return -1;
    }
    free(extra_dup);

    eal_ready = 1;
    eal_no_pci = with_no_pci;
    return 0;
}

static int setup_dpdk_port(uint16_t port_id, uint16_t rxq, uint16_t txq, struct rte_mempool *mp)
{
    struct rte_eth_conf conf;
    uint16_t nports;
    int err;

    nports = rte_eth_dev_count_avail();
    if (port_id >= nports) {
        return -1;
    }

    memset(&conf, 0, sizeof(conf));
    err = rte_eth_dev_configure(port_id, (uint16_t)(rxq + 1u), (uint16_t)(txq + 1u), &conf);
    if (err < 0) {
        return err;
    }
    err = rte_eth_rx_queue_setup(port_id, rxq, 1024, rte_eth_dev_socket_id(port_id), NULL, mp);
    if (err < 0) {
        return err;
    }
    err = rte_eth_tx_queue_setup(port_id, txq, 1024, rte_eth_dev_socket_id(port_id), NULL);
    if (err < 0) {
        return err;
    }
    err = rte_eth_dev_start(port_id);
    if (err < 0) {
        return err;
    }
    rte_eth_promiscuous_enable(port_id);
    return 0;
}

static void ip_for_uav(uint32_t uav_id, uint8_t out[16])
{
    memset(out, 0, 16);
    out[0] = 0xfc;
    out[12] = (uint8_t)((uav_id >> 16) & 0xffu);
    out[13] = (uint8_t)((uav_id >> 8) & 0xffu);
    out[14] = (uint8_t)(uav_id & 0xffu);
    out[15] = (uint8_t)(0x20u + (uav_id % 200u));
}

static void calc_cmd_local(const bridge_uav_state_t *st, bridge_uav_cmd_t *cmd)
{
    double phase;
    if (!st || !cmd) {
        return;
    }
    phase = ((double)(st->round_id % 360u) * 3.1415926) / 180.0 + ((double)(st->uav_id % 13u) * 0.3);

    cmd->uav_id = st->uav_id;
    cmd->round_id = st->round_id;
    cmd->target_lat = st->lat + 0.00015 * cos(phase);
    cmd->target_lon = st->lon + 0.00012 * sin(phase);
    cmd->target_alt = (st->battery < 25.0f) ? 80.0 : 120.0;
    cmd->priority = (st->battery > 60.0f) ? 1.0f : ((st->battery > 30.0f) ? 0.7f : 0.4f);
}

static bridge_uav_slot_t *find_slot(bridge_ctx_t *ctx, uint32_t uav_id)
{
    for (uint32_t i = 0; i < ctx->max_uav; i++) {
        if (ctx->slots[i].used && ctx->slots[i].uav_id == uav_id) {
            return &ctx->slots[i];
        }
    }
    return NULL;
}

static bridge_uav_slot_t *find_or_alloc_slot(bridge_ctx_t *ctx, uint32_t uav_id)
{
    bridge_uav_slot_t *s = find_slot(ctx, uav_id);
    if (s) {
        return s;
    }

    for (uint32_t i = 0; i < ctx->max_uav; i++) {
        if (!ctx->slots[i].used) {
            memset(&ctx->slots[i], 0, sizeof(ctx->slots[i]));
            ctx->slots[i].used = 1;
            ctx->slots[i].uav_id = uav_id;
            return &ctx->slots[i];
        }
    }
    return NULL;
}

static int ensure_slot_local_allocated(bridge_ctx_t *ctx, bridge_uav_slot_t *slot)
{
    uint8_t ip[16];
    vmmu_ipv6_token_t token64;
    int rc;

    if ((slot->state_ptr.hi != 0 || slot->state_ptr.lo != 0) &&
        (slot->cmd_ptr.hi != 0 || slot->cmd_ptr.lo != 0)) {
        return FC_RUNTIME_OK;
    }

    token64 = 0x1000ull + (uint64_t)slot->uav_id;
    ip_for_uav(slot->uav_id, ip);

    rc = vmmu_bind_peer(ctx->h, token64, ip);
    if (rc != FC_RUNTIME_OK) {
        return rc;
    }

    if (slot->state_ptr.hi == 0 && slot->state_ptr.lo == 0) {
        rc = vmmu_malloc_on(ctx->h, token64, (uint32_t)sizeof(bridge_uav_state_t), &slot->state_ptr);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
    }

    if (slot->cmd_ptr.hi == 0 && slot->cmd_ptr.lo == 0) {
        rc = vmmu_malloc_on(ctx->h, token64, (uint32_t)sizeof(bridge_uav_cmd_t), &slot->cmd_ptr);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
    }

    return FC_RUNTIME_OK;
}

static int hex_to_ip16(const char *s, uint8_t out[16])
{
    if (!s || strlen(s) != 32) {
        return -1;
    }
    for (int i = 0; i < 16; i++) {
        char hi = s[i * 2];
        char lo = s[i * 2 + 1];
        int v1 = (hi >= '0' && hi <= '9') ? (hi - '0') : ((hi >= 'a' && hi <= 'f') ? (hi - 'a' + 10) : ((hi >= 'A' && hi <= 'F') ? (hi - 'A' + 10) : -1));
        int v2 = (lo >= '0' && lo <= '9') ? (lo - '0') : ((lo >= 'a' && lo <= 'f') ? (lo - 'a' + 10) : ((lo >= 'A' && lo <= 'F') ? (lo - 'A' + 10) : -1));
        if (v1 < 0 || v2 < 0) {
            return -1;
        }
        out[i] = (uint8_t)((v1 << 4) | v2);
    }
    return 0;
}

int vmmu_ros2_bridge_open(uint32_t max_uav, uint16_t ack_window, uint32_t timeout_ms)
{
    uint8_t default_peer[16] = {0xfc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};

    if (g_ctx.inited) {
        return FC_RUNTIME_OK;
    }

    if (max_uav == 0 || max_uav > VMMU_BRIDGE_MAX_UAV) {
        max_uav = 128;
    }

    if (ensure_eal(1) != 0) {
        return FC_RUNTIME_EUNSUPPORTED;
    }

    if (fc_runtime_init(64ull * 1024ull * 1024ull, 0) != 0) {
        return FC_RUNTIME_ENOMEM;
    }

    g_ctx.h = vmmu_open(mock_exchange, NULL, default_peer, 0x1000ull, 1, ack_window ? ack_window : 64, timeout_ms ? timeout_ms : 1000);
    if (!g_ctx.h) {
        fc_runtime_fini();
        return FC_RUNTIME_EUNSUPPORTED;
    }

    memset(g_ctx.slots, 0, sizeof(g_ctx.slots));
    g_ctx.max_uav = max_uav;
    g_ctx.mode = BRIDGE_MODE_LOCAL;
    g_ctx.inited = 1;
    return FC_RUNTIME_OK;
}

int vmmu_ros2_bridge_open_dpdk(uint32_t max_uav, uint32_t timeout_ms, uint16_t session_id)
{
    struct fc_runtime_dpdk_transport_cfg cfg;
    struct rte_ether_addr dst_mac;
    struct rte_ether_addr src_mac;
    int rc;

    if (g_ctx.inited) {
        return FC_RUNTIME_OK;
    }
    if (session_id == 0) {
        return FC_RUNTIME_EINVAL;
    }
    if (max_uav == 0 || max_uav > VMMU_BRIDGE_MAX_UAV) {
        max_uav = 128;
    }

    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.max_uav = max_uav;

    if (ensure_eal(0) != 0) {
        return FC_RUNTIME_EUNSUPPORTED;
    }
    if (parse_u16_env("VMMU_DPDK_PORT", &g_ctx.dpdk_port, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_RXQ", &g_ctx.dpdk_rxq, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_TXQ", &g_ctx.dpdk_txq, 0) != 0) {
        return FC_RUNTIME_EINVAL;
    }
    if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
        return FC_RUNTIME_EINVAL;
    }

    g_ctx.dpdk_mp = rte_pktmbuf_pool_create(
        "vmmu_ros2_bridge_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
    if (!g_ctx.dpdk_mp) {
        return FC_RUNTIME_ENOMEM;
    }
    rc = setup_dpdk_port(g_ctx.dpdk_port, g_ctx.dpdk_rxq, g_ctx.dpdk_txq, g_ctx.dpdk_mp);
    if (rc < 0) {
        return FC_RUNTIME_EUNSUPPORTED;
    }
    rte_eth_macaddr_get(g_ctx.dpdk_port, &src_mac);

    memset(&cfg, 0, sizeof(cfg));
    cfg.port_id = g_ctx.dpdk_port;
    cfg.rx_queue_id = g_ctx.dpdk_rxq;
    cfg.tx_queue_id = g_ctx.dpdk_txq;
    cfg.mbuf_pool = g_ctx.dpdk_mp;
    cfg.src_mac = src_mac;
    cfg.dst_mac = dst_mac;
    rc = fc_runtime_dpdk_transport_init(&g_ctx.dpdk, &cfg);
    if (rc != 0) {
        return FC_RUNTIME_EUNSUPPORTED;
    }

    rc = fc_runtime_client_init_dpdk(&g_ctx.client, &g_ctx.dpdk, timeout_ms ? timeout_ms : 1000);
    if (rc != FC_RUNTIME_OK) {
        return rc;
    }
    rc = fc_runtime_client_set_session(&g_ctx.client, session_id);
    if (rc != FC_RUNTIME_OK) {
        return rc;
    }
    g_ctx.mode = BRIDGE_MODE_REMOTE_DPDK;
    g_ctx.inited = 1;
    return FC_RUNTIME_OK;
}

int vmmu_ros2_bridge_load_map(const char *map_path)
{
    FILE *fp;
    char line[1024];

    if (!g_ctx.inited || g_ctx.mode != BRIDGE_MODE_REMOTE_DPDK || !map_path) {
        return FC_RUNTIME_EINVAL;
    }

    fp = fopen(map_path, "r");
    if (!fp) {
        return FC_RUNTIME_ENOTFOUND;
    }

    while (fgets(line, sizeof(line), fp)) {
        uint32_t uav_id = 0;
        char ip_hex[64] = {0};
        unsigned session_id = 0;
        unsigned long long state_vaddr = 0;
        unsigned state_size = 0;
        unsigned state_region_id = 0;
        unsigned state_generation = 0;
        unsigned state_total_chunks = 0;
        unsigned state_ack_window = 0;
        unsigned long long cmd_vaddr = 0;
        unsigned cmd_size = 0;
        unsigned cmd_region_id = 0;
        unsigned cmd_generation = 0;
        unsigned cmd_total_chunks = 0;
        unsigned cmd_ack_window = 0;
        int m;
        bridge_uav_slot_t *slot;

        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }

        m = sscanf(line,
                   "%u,%63[^,],%u,%llu,%u,%u,%u,%u,%u,%llu,%u,%u,%u,%u,%u",
                   &uav_id,
                   ip_hex,
                   &session_id,
                   &state_vaddr,
                   &state_size,
                   &state_region_id,
                   &state_generation,
                   &state_total_chunks,
                   &state_ack_window,
                   &cmd_vaddr,
                   &cmd_size,
                   &cmd_region_id,
                   &cmd_generation,
                   &cmd_total_chunks,
                   &cmd_ack_window);
        if (m != 15) {
            continue;
        }

        slot = find_or_alloc_slot(&g_ctx, uav_id);
        if (!slot) {
            continue;
        }

        memset(&slot->state_mem, 0, sizeof(slot->state_mem));
        memset(&slot->cmd_mem, 0, sizeof(slot->cmd_mem));
        if (hex_to_ip16(ip_hex, slot->state_mem.peer_ip) != 0) {
            continue;
        }
        memcpy(slot->cmd_mem.peer_ip, slot->state_mem.peer_ip, 16);

        slot->state_mem.session_id = (uint16_t)session_id;
        slot->state_mem.vaddr = (uint64_t)state_vaddr;
        slot->state_mem.size = (uint32_t)state_size;
        slot->state_mem.region_id = (uint32_t)state_region_id;
        slot->state_mem.generation = (uint16_t)state_generation;
        slot->state_mem.total_chunks = (uint16_t)state_total_chunks;
        slot->state_mem.ack_window = (uint16_t)state_ack_window;

        slot->cmd_mem.session_id = (uint16_t)session_id;
        slot->cmd_mem.vaddr = (uint64_t)cmd_vaddr;
        slot->cmd_mem.size = (uint32_t)cmd_size;
        slot->cmd_mem.region_id = (uint32_t)cmd_region_id;
        slot->cmd_mem.generation = (uint16_t)cmd_generation;
        slot->cmd_mem.total_chunks = (uint16_t)cmd_total_chunks;
        slot->cmd_mem.ack_window = (uint16_t)cmd_ack_window;

        slot->has_remote = 1;
    }

    fclose(fp);
    return FC_RUNTIME_OK;
}

void vmmu_ros2_bridge_close(void)
{
    if (!g_ctx.inited) {
        return;
    }

    if (g_ctx.mode == BRIDGE_MODE_LOCAL) {
        for (uint32_t i = 0; i < g_ctx.max_uav; i++) {
            bridge_uav_slot_t *s = &g_ctx.slots[i];
            if (!s->used) {
                continue;
            }
            if (s->state_ptr.hi || s->state_ptr.lo) {
                (void)vmmu_free(g_ctx.h, s->state_ptr);
            }
            if (s->cmd_ptr.hi || s->cmd_ptr.lo) {
                (void)vmmu_free(g_ctx.h, s->cmd_ptr);
            }
        }
        vmmu_close(g_ctx.h);
        g_ctx.h = NULL;
        fc_runtime_fini();
    } else if (g_ctx.mode == BRIDGE_MODE_REMOTE_DPDK) {
        rte_eth_dev_stop(g_ctx.dpdk_port);
        rte_eth_dev_close(g_ctx.dpdk_port);
    }

    memset(&g_ctx, 0, sizeof(g_ctx));
}

int vmmu_ros2_bridge_step(uint32_t uav_id,
                          uint32_t round_id,
                          double lat,
                          double lon,
                          double alt,
                          double vx,
                          double vy,
                          double vz,
                          float battery,
                          double *out_lat,
                          double *out_lon,
                          double *out_alt,
                          float *out_priority)
{
    bridge_uav_slot_t *slot;

    if (!g_ctx.inited) {
        return FC_RUNTIME_EUNSUPPORTED;
    }
    if (!out_lat || !out_lon || !out_alt || !out_priority) {
        return FC_RUNTIME_EINVAL;
    }

    slot = find_or_alloc_slot(&g_ctx, uav_id);
    if (!slot) {
        return FC_RUNTIME_ENOSPACE;
    }

    /*
     * M0 stale-state guard (both local/remote modes):
     * only strictly newer round(state_tick) can advance state.
     */
    if (slot->last_state_tick != 0 && round_id <= slot->last_state_tick) {
        if (slot->last_cmd_valid) {
            *out_lat = slot->last_cmd.target_lat;
            *out_lon = slot->last_cmd.target_lon;
            *out_alt = slot->last_cmd.target_alt;
            *out_priority = slot->last_cmd.priority;
            return FC_RUNTIME_OK;
        }
        return FC_RUNTIME_EREPLAY;
    }

    if (g_ctx.mode == BRIDGE_MODE_LOCAL) {
        bridge_uav_state_t st;
        bridge_uav_state_t st_back;
        bridge_uav_cmd_t cmd;
        bridge_uav_cmd_t cmd_back;
        vmmu_commit_token_t tok;
        int rc;

        rc = ensure_slot_local_allocated(&g_ctx, slot);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }

        memset(&st, 0, sizeof(st));
        st.uav_id = uav_id;
        st.round_id = round_id;
        st.lat = lat;
        st.lon = lon;
        st.alt = alt;
        st.vx = vx;
        st.vy = vy;
        st.vz = vz;
        st.battery = battery;

        rc = vmmu_store(g_ctx.h, slot->state_ptr, 0, (const uint8_t *)&st, (uint32_t)sizeof(st));
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        rc = vmmu_commit(g_ctx.h, slot->state_ptr, &tok);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        rc = vmmu_wait(g_ctx.h, slot->state_ptr, &tok, 1000);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        slot->last_state_tick = round_id;

        rc = vmmu_load(g_ctx.h, slot->state_ptr, 0, (uint8_t *)&st_back, (uint32_t)sizeof(st_back));
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }

        calc_cmd_local(&st_back, &cmd);
        rc = vmmu_store(g_ctx.h, slot->cmd_ptr, 0, (const uint8_t *)&cmd, (uint32_t)sizeof(cmd));
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        rc = vmmu_commit(g_ctx.h, slot->cmd_ptr, &tok);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        rc = vmmu_wait(g_ctx.h, slot->cmd_ptr, &tok, 1000);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }

        rc = vmmu_load(g_ctx.h, slot->cmd_ptr, 0, (uint8_t *)&cmd_back, (uint32_t)sizeof(cmd_back));
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }

        if (cmd_back.uav_id != uav_id) {
            return FC_RUNTIME_EINVAL;
        }
        if (slot->last_cmd_valid && cmd_back.round_id <= slot->last_cmd_seq) {
            *out_lat = slot->last_cmd.target_lat;
            *out_lon = slot->last_cmd.target_lon;
            *out_alt = slot->last_cmd.target_alt;
            *out_priority = slot->last_cmd.priority;
            return FC_RUNTIME_OK;
        }
        slot->last_cmd_seq = cmd_back.round_id;
        slot->last_cmd = cmd_back;
        slot->last_cmd_valid = 1;
        *out_lat = slot->last_cmd.target_lat;
        *out_lon = slot->last_cmd.target_lon;
        *out_alt = slot->last_cmd.target_alt;
        *out_priority = slot->last_cmd.priority;
        return FC_RUNTIME_OK;
    }

    if (g_ctx.mode == BRIDGE_MODE_REMOTE_DPDK) {
        bridge_uav_state_t st;
        bridge_uav_cmd_t cmd;
        int rc;

        if (!slot->has_remote) {
            return FC_RUNTIME_ENOTFOUND;
        }

        memset(&st, 0, sizeof(st));
        st.uav_id = uav_id;
        st.round_id = round_id;
        st.lat = lat;
        st.lon = lon;
        st.alt = alt;
        st.vx = vx;
        st.vy = vy;
        st.vz = vz;
        st.battery = battery;

        rc = fc_runtime_client_set_session(&g_ctx.client, slot->state_mem.session_id);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        rc = fc_runtime_client_remote_write(&g_ctx.client, &slot->state_mem, (const uint8_t *)&st, (uint32_t)sizeof(st));
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        slot->last_state_tick = round_id;

        rc = fc_runtime_client_set_session(&g_ctx.client, slot->cmd_mem.session_id);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }
        memset(&cmd, 0, sizeof(cmd));
        rc = fc_runtime_client_remote_read(&g_ctx.client, &slot->cmd_mem, 0, (uint32_t)sizeof(cmd), (uint8_t *)&cmd);
        if (rc != FC_RUNTIME_OK) {
            return rc;
        }

        if (cmd.uav_id != uav_id) {
            return FC_RUNTIME_EINVAL;
        }

        /*
         * Minimal cmd_seq guard:
         * cmd.round_id serves as cmd_seq, older/duplicate command reuses last command.
         */
        if (slot->last_cmd_valid && cmd.round_id <= slot->last_cmd_seq) {
            *out_lat = slot->last_cmd.target_lat;
            *out_lon = slot->last_cmd.target_lon;
            *out_alt = slot->last_cmd.target_alt;
            *out_priority = slot->last_cmd.priority;
            return FC_RUNTIME_OK;
        }

        slot->last_cmd_seq = cmd.round_id;
        slot->last_cmd = cmd;
        slot->last_cmd_valid = 1;
        *out_lat = slot->last_cmd.target_lat;
        *out_lon = slot->last_cmd.target_lon;
        *out_alt = slot->last_cmd.target_alt;
        *out_priority = slot->last_cmd.priority;
        return FC_RUNTIME_OK;
    }

    return FC_RUNTIME_EUNSUPPORTED;
}

const char *vmmu_ros2_bridge_errstr(int rc)
{
    switch (rc) {
    case -1:
        return "EIO_TRANSPORT";
    case -2:
        return "ETIMEOUT_TRANSPORT";
    case -1002:
        return "EIO_RX";
    case -1003:
        return "EIO_MISMATCH";
    case FC_RUNTIME_OK:
        return "OK";
    case FC_RUNTIME_EINVAL:
        return "EINVAL";
    case FC_RUNTIME_ENOMEM:
        return "ENOMEM";
    case FC_RUNTIME_ENOTFOUND:
        return "ENOTFOUND";
    case FC_RUNTIME_ERANGE:
        return "ERANGE";
    case FC_RUNTIME_ENOSPACE:
        return "ENOSPACE";
    case FC_RUNTIME_EUNSUPPORTED:
        return "EUNSUPPORTED";
    case FC_RUNTIME_EREPLAY:
        return "EREPLAY";
    case FC_RUNTIME_ELATE_REPLAY:
        return "ELATE_REPLAY";
    default:
        return "EUNKNOWN";
    }
}
