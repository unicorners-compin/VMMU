#include <arpa/inet.h>
#include <rte_eal.h>
#include <rte_ether.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <math.h>

#include "runtime.h"
#include "runtime_client.h"
#include "runtime_dpdk_transport.h"

#define MAX_UAV 2048u
#define FC_EAL_ARGV_MAX 64

typedef struct uav_state {
    uint32_t uav_id;
    uint32_t round_id;
    double lat;
    double lon;
    double alt;
    float battery;
} uav_state_t;

typedef struct uav_cmd {
    uint32_t uav_id;
    uint32_t round_id;
    double target_lat;
    double target_lon;
    double target_alt;
    float speed;
} uav_cmd_t;

typedef struct map_row {
    uint32_t uav_id;
    struct fc_runtime_remote_mem state;
    struct fc_runtime_remote_mem cmd;
} map_row_t;

static int parse_u16_env(const char *name, uint16_t *out, uint16_t defval)
{
    const char *v = getenv(name);
    char *end = NULL;
    unsigned long n;
    if (!out)
        return -1;
    if (!v || v[0] == '\0') {
        *out = defval;
        return 0;
    }
    n = strtoul(v, &end, 0);
    if (!end || *end != '\0' || n > 0xffffu)
        return -1;
    *out = (uint16_t)n;
    return 0;
}

static int parse_u32_env(const char *name, uint32_t *out, uint32_t defval)
{
    const char *v = getenv(name);
    char *end = NULL;
    unsigned long n;
    if (!out)
        return -1;
    if (!v || v[0] == '\0') {
        *out = defval;
        return 0;
    }
    n = strtoul(v, &end, 0);
    if (!end || *end != '\0' || n > 0xfffffffful)
        return -1;
    *out = (uint32_t)n;
    return 0;
}

static int parse_mac_env(const char *name, struct rte_ether_addr *out)
{
    const char *v = getenv(name);
    if (!v || v[0] == '\0' || !out)
        return -1;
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

    if (!base || !out_argv || out_max <= 0)
        return -1;
    for (int i = 0; i < base_argc && argc < out_max; i++)
        out_argv[argc++] = base[i];
    if (!extra || extra[0] == '\0') {
        if (extra_buf_out)
            *extra_buf_out = NULL;
        return argc;
    }
    dup = strdup(extra);
    if (!dup)
        return -1;
    tok = strtok_r(dup, " \t", &save);
    while (tok) {
        if (argc >= out_max) {
            free(dup);
            return -1;
        }
        out_argv[argc++] = tok;
        tok = strtok_r(NULL, " \t", &save);
    }
    if (extra_buf_out)
        *extra_buf_out = dup;
    else
        free(dup);
    return argc;
}

static int setup_dpdk_port(uint16_t port_id, uint16_t rxq, uint16_t txq, struct rte_mempool *mp)
{
    struct rte_eth_conf conf;
    uint16_t nports;
    int err;

    nports = rte_eth_dev_count_avail();
    if (port_id >= nports)
        return -1;

    memset(&conf, 0, sizeof(conf));
    err = rte_eth_dev_configure(port_id, (uint16_t)(rxq + 1u), (uint16_t)(txq + 1u), &conf);
    if (err < 0)
        return err;
    err = rte_eth_rx_queue_setup(port_id, rxq, 1024, rte_eth_dev_socket_id(port_id), NULL, mp);
    if (err < 0)
        return err;
    err = rte_eth_tx_queue_setup(port_id, txq, 1024, rte_eth_dev_socket_id(port_id), NULL);
    if (err < 0)
        return err;
    err = rte_eth_dev_start(port_id);
    if (err < 0)
        return err;
    rte_eth_promiscuous_enable(port_id);
    return 0;
}

static int load_map(const char *map_path, map_row_t rows[MAX_UAV], uint32_t *out_n)
{
    FILE *fp = NULL;
    char line[1024];
    uint32_t n = 0;

    if (!map_path || !rows || !out_n)
        return -1;

    fp = fopen(map_path, "r");
    if (!fp)
        return -1;

    while (fgets(line, sizeof(line), fp)) {
        map_row_t *r;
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

        if (line[0] == '#' || line[0] == '\n')
            continue;
        if (n >= MAX_UAV)
            break;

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
        if (m != 15)
            continue;

        r = &rows[n++];
        memset(r, 0, sizeof(*r));
        r->uav_id = uav_id;

        memset(&r->state, 0, sizeof(r->state));
        memset(&r->cmd, 0, sizeof(r->cmd));

        if (strlen(ip_hex) == 32) {
            for (int j = 0; j < 16; j++) {
                char hs[3] = {ip_hex[j * 2], ip_hex[j * 2 + 1], '\0'};
                uint8_t b = (uint8_t)strtoul(hs, NULL, 16);
                r->state.peer_ip[j] = b;
                r->cmd.peer_ip[j] = b;
            }
        }
        r->state.session_id = (uint16_t)session_id;
        r->state.vaddr = (uint64_t)state_vaddr;
        r->state.size = (uint32_t)state_size;
        r->state.region_id = (uint32_t)state_region_id;
        r->state.generation = (uint16_t)state_generation;
        r->state.total_chunks = (uint16_t)state_total_chunks;
        r->state.ack_window = (uint16_t)state_ack_window;

        r->cmd.session_id = (uint16_t)session_id;
        r->cmd.vaddr = (uint64_t)cmd_vaddr;
        r->cmd.size = (uint32_t)cmd_size;
        r->cmd.region_id = (uint32_t)cmd_region_id;
        r->cmd.generation = (uint16_t)cmd_generation;
        r->cmd.total_chunks = (uint16_t)cmd_total_chunks;
        r->cmd.ack_window = (uint16_t)cmd_ack_window;
    }

    fclose(fp);
    *out_n = n;
    return 0;
}

static int select_uavs(const char *spec, map_row_t rows[MAX_UAV], uint32_t n, uint8_t selected[MAX_UAV], uint32_t *out_sel)
{
    if (!spec || !rows || !selected || !out_sel)
        return -1;

    memset(selected, 0, MAX_UAV);
    *out_sel = 0;

    if (strcmp(spec, "all") == 0) {
        for (uint32_t i = 0; i < n; i++) {
            selected[i] = 1;
            (*out_sel)++;
        }
        return 0;
    }

    {
        char *dup = strdup(spec);
        char *tok = NULL;
        char *save = NULL;
        if (!dup)
            return -1;
        tok = strtok_r(dup, ",", &save);
        while (tok) {
            uint32_t id = (uint32_t)strtoul(tok, NULL, 10);
            for (uint32_t i = 0; i < n; i++) {
                if (rows[i].uav_id == id && !selected[i]) {
                    selected[i] = 1;
                    (*out_sel)++;
                    break;
                }
            }
            tok = strtok_r(NULL, ",", &save);
        }
        free(dup);
    }

    return *out_sel == 0 ? -1 : 0;
}

static int find_uav_index(map_row_t rows[MAX_UAV], uint32_t n, uint32_t uav_id)
{
    for (uint32_t i = 0; i < n; i++) {
        if (rows[i].uav_id == uav_id)
            return (int)i;
    }
    return -1;
}

static uint64_t mono_us_now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    if (x < y)
        return -1;
    if (x > y)
        return 1;
    return 0;
}

static void usage(const char *prog)
{
    printf("Usage:\n");
    printf("  %s <edge_ip> <edge_port> <map_csv> read-state <uav_list|all>\n", prog);
    printf("  %s <edge_ip> <edge_port> <map_csv> read-cmd   <uav_list|all>\n", prog);
    printf("  %s <edge_ip> <edge_port> <map_csv> write-cmd  <uav_list|all> <lat> <lon> <alt> <speed> <round_id>\n", prog);
    printf("  %s <edge_ip> <edge_port> <map_csv> write-read-check <writer_uav_id> <observer_uav_id> <lat> <lon> <alt> <speed> <round_id>\n", prog);
    printf("  %s <edge_ip> <edge_port> <map_csv> bench-cmd-rw <uav_list|all> <iterations> <round_base>\n", prog);
    printf("  %s <edge_ip> <edge_port> <map_csv> bench-cmd-rw-failclose <uav_list|all> <iterations> <round_base> <fail_threshold>\n", prog);
    printf("     env: FAILCLOSE_PROBE_INTERVAL (default 2), FAILCLOSE_UNFREEZE_SUCCESSES (default 1)\n");
    printf("          FAILCLOSE_INJECT_UAV_ID, FAILCLOSE_INJECT_FROM_ITER, FAILCLOSE_INJECT_UNTIL_ITER(optional)\n");
}

int main(int argc, char **argv)
{
    const char *edge_ip;
    uint16_t edge_port;
    const char *map_path;
    const char *op;
    const char *uav_spec;

    uint16_t port = 0, rxq = 0, txq = 0;
    char lcore_arg[16];
    char *lcore_env;
    char *base_argv[] = {"cloud-vmmu-batch", "--no-huge", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
    char *argv_buf[FC_EAL_ARGV_MAX];
    char *extra_dup = NULL;
    const char *extra = getenv("VMMU_DPDK_EAL_ARGS");
    int eal_argc;

    struct fc_runtime_dpdk_transport dpdk;
    struct fc_runtime_dpdk_transport_cfg dpdk_cfg;
    struct rte_mempool *dpdk_mp = NULL;
    struct rte_ether_addr dst_mac;
    struct rte_ether_addr src_mac;
    struct fc_runtime_client client;
    map_row_t rows[MAX_UAV];
    uint8_t selected[MAX_UAV];
    uint32_t n = 0;
    uint32_t sel_n = 0;
    int rc;

    (void)edge_ip;
    (void)edge_port;

    if (argc < 6) {
        usage(argv[0]);
        return 1;
    }

    edge_ip = argv[1];
    edge_port = (uint16_t)strtoul(argv[2], NULL, 10);
    map_path = argv[3];
    op = argv[4];
    uav_spec = argv[5];

    if (parse_u16_env("VMMU_DPDK_PORT", &port, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_RXQ", &rxq, 0) != 0 ||
        parse_u16_env("VMMU_DPDK_TXQ", &txq, 0) != 0) {
        printf("FAIL: invalid VMMU_DPDK_PORT/RXQ/TXQ\n");
        return 2;
    }
    if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
        printf("FAIL: VMMU_DPDK_DST_MAC is required\n");
        return 3;
    }

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0')
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    else
        snprintf(lcore_arg, sizeof(lcore_arg), "1");

    eal_argc = build_eal_argv(base_argv,
                              (int)(sizeof(base_argv) / sizeof(base_argv[0])),
                              extra,
                              argv_buf,
                              FC_EAL_ARGV_MAX,
                              &extra_dup);
    if (eal_argc < 0 || rte_eal_init(eal_argc, argv_buf) < 0) {
        free(extra_dup);
        printf("FAIL: rte_eal_init\n");
        return 4;
    }
    free(extra_dup);

    dpdk_mp = rte_pktmbuf_pool_create(
        "cloud_vmmu_batch_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
    if (!dpdk_mp) {
        printf("FAIL: rte_pktmbuf_pool_create\n");
        return 5;
    }
    rc = setup_dpdk_port(port, rxq, txq, dpdk_mp);
    if (rc < 0) {
        printf("FAIL: setup_dpdk_port rc=%d\n", rc);
        return 6;
    }

    rte_eth_macaddr_get(port, &src_mac);
    memset(&dpdk_cfg, 0, sizeof(dpdk_cfg));
    dpdk_cfg.port_id = port;
    dpdk_cfg.rx_queue_id = rxq;
    dpdk_cfg.tx_queue_id = txq;
    dpdk_cfg.mbuf_pool = dpdk_mp;
    dpdk_cfg.src_mac = src_mac;
    dpdk_cfg.dst_mac = dst_mac;
    rc = fc_runtime_dpdk_transport_init(&dpdk, &dpdk_cfg);
    if (rc != 0) {
        printf("FAIL: fc_runtime_dpdk_transport_init\n");
        return 7;
    }
    rc = fc_runtime_client_init_dpdk(&client, &dpdk, 1000);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: client_init_dpdk rc=%d\n", rc);
        return 8;
    }
    client.req_seq = (uint32_t)(time(NULL) ^ (uint32_t)getpid() ^ 0x5a5a0000u);

    if (load_map(map_path, rows, &n) != 0 || n == 0) {
        printf("FAIL: load_map path=%s\n", map_path);
        return 9;
    }
    if (strcmp(op, "write-read-check") != 0) {
        if (select_uavs(uav_spec, rows, n, selected, &sel_n) != 0) {
            printf("FAIL: invalid uav_list=%s\n", uav_spec);
            return 10;
        }
    }

    if (strcmp(op, "read-state") == 0) {
        for (uint32_t i = 0; i < n; i++) {
            uav_state_t s;
            if (!selected[i])
                continue;
            rc = fc_runtime_client_set_session(&client, rows[i].state.session_id);
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d(set_session)\n", rows[i].uav_id, rc);
                continue;
            }
            memset(&s, 0, sizeof(s));
            rc = fc_runtime_client_remote_read(&client, &rows[i].state, 0, (uint32_t)sizeof(s), (uint8_t *)&s);
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d\n", rows[i].uav_id, rc);
                continue;
            }
            printf("STATE uav=%u round=%u lat=%.9f lon=%.9f alt=%.3f battery=%.2f\n",
                   rows[i].uav_id, s.round_id, s.lat, s.lon, s.alt, s.battery);
        }
    } else if (strcmp(op, "read-cmd") == 0) {
        for (uint32_t i = 0; i < n; i++) {
            uav_cmd_t c;
            if (!selected[i])
                continue;
            rc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d(set_session)\n", rows[i].uav_id, rc);
                continue;
            }
            memset(&c, 0, sizeof(c));
            rc = fc_runtime_client_remote_read(&client, &rows[i].cmd, 0, (uint32_t)sizeof(c), (uint8_t *)&c);
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d\n", rows[i].uav_id, rc);
                continue;
            }
            printf("CMD uav=%u round=%u lat=%.9f lon=%.9f alt=%.3f speed=%.3f\n",
                   rows[i].uav_id, c.round_id, c.target_lat, c.target_lon, c.target_alt, c.speed);
        }
    } else if (strcmp(op, "write-cmd") == 0) {
        double lat, lon, alt;
        float speed;
        uint32_t round_id;
        if (argc < 11) {
            usage(argv[0]);
            return 11;
        }
        lat = strtod(argv[6], NULL);
        lon = strtod(argv[7], NULL);
        alt = strtod(argv[8], NULL);
        speed = (float)strtod(argv[9], NULL);
        round_id = (uint32_t)strtoul(argv[10], NULL, 10);

        for (uint32_t i = 0; i < n; i++) {
            uav_cmd_t c;
            if (!selected[i])
                continue;
            rc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d(set_session)\n", rows[i].uav_id, rc);
                continue;
            }
            memset(&c, 0, sizeof(c));
            c.uav_id = rows[i].uav_id;
            c.round_id = round_id;
            c.target_lat = lat;
            c.target_lon = lon;
            c.target_alt = alt;
            c.speed = speed;
            rc = fc_runtime_client_remote_write(&client, &rows[i].cmd, (const uint8_t *)&c, (uint32_t)sizeof(c));
            if (rc != FC_RUNTIME_OK) {
                printf("ERR uav=%u rc=%d\n", rows[i].uav_id, rc);
                continue;
            }
            printf("WRITE_OK uav=%u round=%u alt=%.3f\n", rows[i].uav_id, round_id, alt);
        }
    } else if (strcmp(op, "write-read-check") == 0) {
        uint32_t writer_uav_id, observer_uav_id, round_id;
        int writer_idx, observer_idx;
        double lat, lon, alt;
        float speed;
        uav_cmd_t write_cmd;
        uav_cmd_t writer_read;
        uav_cmd_t observer_read;

        if (argc < 12) {
            usage(argv[0]);
            return 11;
        }
        writer_uav_id = (uint32_t)strtoul(argv[5], NULL, 10);
        observer_uav_id = (uint32_t)strtoul(argv[6], NULL, 10);
        lat = strtod(argv[7], NULL);
        lon = strtod(argv[8], NULL);
        alt = strtod(argv[9], NULL);
        speed = (float)strtod(argv[10], NULL);
        round_id = (uint32_t)strtoul(argv[11], NULL, 10);

        writer_idx = find_uav_index(rows, n, writer_uav_id);
        observer_idx = find_uav_index(rows, n, observer_uav_id);
        if (writer_idx < 0 || observer_idx < 0) {
            printf("FAIL: writer/observer not found writer=%u observer=%u\n",
                   writer_uav_id, observer_uav_id);
            return 13;
        }

        memset(&write_cmd, 0, sizeof(write_cmd));
        write_cmd.uav_id = rows[(uint32_t)writer_idx].uav_id;
        write_cmd.round_id = round_id;
        write_cmd.target_lat = lat;
        write_cmd.target_lon = lon;
        write_cmd.target_alt = alt;
        write_cmd.speed = speed;

        rc = fc_runtime_client_set_session(&client, rows[(uint32_t)writer_idx].cmd.session_id);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: writer set_session rc=%d\n", rc);
            return 14;
        }
        rc = fc_runtime_client_remote_write(
            &client, &rows[(uint32_t)writer_idx].cmd, (const uint8_t *)&write_cmd, (uint32_t)sizeof(write_cmd));
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: writer write rc=%d\n", rc);
            return 15;
        }

        memset(&writer_read, 0, sizeof(writer_read));
        rc = fc_runtime_client_remote_read(
            &client, &rows[(uint32_t)writer_idx].cmd, 0, (uint32_t)sizeof(writer_read), (uint8_t *)&writer_read);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: writer readback rc=%d\n", rc);
            return 16;
        }

        rc = fc_runtime_client_set_session(&client, rows[(uint32_t)observer_idx].cmd.session_id);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: observer set_session rc=%d\n", rc);
            return 17;
        }
        memset(&observer_read, 0, sizeof(observer_read));
        rc = fc_runtime_client_remote_read(
            &client, &rows[(uint32_t)observer_idx].cmd, 0, (uint32_t)sizeof(observer_read), (uint8_t *)&observer_read);
        if (rc != FC_RUNTIME_OK) {
            printf("FAIL: observer read rc=%d\n", rc);
            return 18;
        }

        printf("CHECK writer_uav=%u writer_round=%u writer_alt=%.3f observer_uav=%u observer_round=%u observer_alt=%.3f\n",
               writer_uav_id,
               writer_read.round_id,
               writer_read.target_alt,
               observer_uav_id,
               observer_read.round_id,
               observer_read.target_alt);

        if (writer_read.round_id != round_id || fabs(writer_read.target_alt - alt) > 1e-6) {
            printf("FAIL: writer readback mismatch expected_round=%u expected_alt=%.3f\n", round_id, alt);
            return 19;
        }
        if (observer_read.round_id == round_id && fabs(observer_read.target_alt - alt) <= 1e-6) {
            printf("FAIL: isolation broken observer mirrors writer\n");
            return 20;
        }
        printf("CHECK_PASS writer=%u observer=%u\n", writer_uav_id, observer_uav_id);
    } else if (strcmp(op, "bench-cmd-rw") == 0) {
        uint32_t iterations, round_base;
        uint64_t t_all0, t_all1;
        uint64_t *lat_us = NULL;
        uint64_t *iter_lat_us = NULL;
        uint64_t lat_count = 0;
        uint64_t lat_cap;
        uint64_t pair_ok = 0;
        uint64_t pair_err = 0;
        uint64_t op_ok = 0;
        uint64_t lat_sum = 0;
        uint64_t err_set_session = 0;
        uint64_t err_write = 0;
        uint64_t err_write_enotfound = 0;
        uint64_t err_write_ereplay = 0;
        uint64_t err_write_elate = 0;
        uint64_t err_write_other = 0;
        uint64_t err_read = 0;
        uint64_t err_mismatch = 0;
        uint64_t p50, p95, p99;
        double elapsed_s, pair_rate, op_rate;

        if (argc < 8) {
            usage(argv[0]);
            return 11;
        }
        iterations = (uint32_t)strtoul(argv[6], NULL, 10);
        round_base = (uint32_t)strtoul(argv[7], NULL, 10);
        if (iterations == 0 || sel_n == 0) {
            printf("FAIL: iterations and selected UAVs must be > 0\n");
            return 21;
        }

        lat_cap = (uint64_t)iterations * (uint64_t)sel_n;
        lat_us = (uint64_t *)calloc((size_t)lat_cap, sizeof(uint64_t));
        if (!lat_us) {
            printf("FAIL: no memory for latency samples\n");
            return 22;
        }

        t_all0 = mono_us_now();
        for (uint32_t it = 0; it < iterations; it++) {
            uint64_t iter_t0 = mono_us_now();
            uint64_t iter_t1;
            uint64_t iter_lat_count = 0;
            uint64_t iter_lat_sum = 0;
            uint64_t iter_ok = 0;
            uint64_t iter_err = 0;
            uint64_t iter_err_set_session = 0;
            uint64_t iter_err_write = 0;
            uint64_t iter_err_write_enotfound = 0;
            uint64_t iter_err_write_ereplay = 0;
            uint64_t iter_err_write_elate = 0;
            uint64_t iter_err_write_other = 0;
            uint64_t iter_err_read = 0;
            uint64_t iter_err_mismatch = 0;
            uint64_t iter_p50 = 0;
            uint64_t iter_p95 = 0;
            uint64_t iter_p99 = 0;
            double iter_elapsed_s;
            double iter_pair_rate;

            if (!iter_lat_us) {
                iter_lat_us = (uint64_t *)calloc((size_t)sel_n, sizeof(uint64_t));
                if (!iter_lat_us) {
                    free(lat_us);
                    printf("FAIL: no memory for iter latency samples\n");
                    return 24;
                }
            }
            for (uint32_t i = 0; i < n; i++) {
                uav_cmd_t wr;
                uav_cmd_t rd;
                uint64_t t0, t1;
                uint32_t round_id;

                if (!selected[i])
                    continue;
                round_id = round_base + it;
                memset(&wr, 0, sizeof(wr));
                wr.uav_id = rows[i].uav_id;
                wr.round_id = round_id;
                wr.target_lat = 39.900000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                wr.target_lon = 116.400000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                wr.target_alt = 120.0 + (double)(rows[i].uav_id % 30u);
                wr.speed = 3.0f + (float)(rows[i].uav_id % 5u) * 0.1f;

                rc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
                if (rc != FC_RUNTIME_OK) {
                    pair_err++;
                    iter_err++;
                    err_set_session++;
                    iter_err_set_session++;
                    continue;
                }
                t0 = mono_us_now();
                rc = fc_runtime_client_remote_write(&client, &rows[i].cmd, (const uint8_t *)&wr, (uint32_t)sizeof(wr));
                if (rc != FC_RUNTIME_OK) {
                    pair_err++;
                    iter_err++;
                    err_write++;
                    iter_err_write++;
                    if (rc == FC_RUNTIME_ENOTFOUND) {
                        err_write_enotfound++;
                        iter_err_write_enotfound++;
                    } else if (rc == FC_RUNTIME_EREPLAY) {
                        err_write_ereplay++;
                        iter_err_write_ereplay++;
                    } else if (rc == FC_RUNTIME_ELATE_REPLAY) {
                        err_write_elate++;
                        iter_err_write_elate++;
                    } else {
                        err_write_other++;
                        iter_err_write_other++;
                    }
                    continue;
                }
                rc = fc_runtime_client_remote_read(&client, &rows[i].cmd, 0, (uint32_t)sizeof(rd), (uint8_t *)&rd);
                t1 = mono_us_now();
                if (rc != FC_RUNTIME_OK) {
                    pair_err++;
                    iter_err++;
                    err_read++;
                    iter_err_read++;
                    continue;
                }
                if (rd.round_id != round_id || fabs(rd.target_alt - wr.target_alt) > 1e-6) {
                    pair_err++;
                    iter_err++;
                    err_mismatch++;
                    iter_err_mismatch++;
                    continue;
                }
                pair_ok++;
                iter_ok++;
                op_ok += 2;
                if (lat_count < lat_cap) {
                    lat_us[lat_count++] = (t1 >= t0) ? (t1 - t0) : 0;
                    lat_sum += lat_us[lat_count - 1];
                }
                if (iter_lat_count < sel_n) {
                    iter_lat_us[iter_lat_count++] = (t1 >= t0) ? (t1 - t0) : 0;
                    iter_lat_sum += iter_lat_us[iter_lat_count - 1];
                }
            }

            iter_t1 = mono_us_now();
            if (iter_lat_count > 0) {
                qsort(iter_lat_us, (size_t)iter_lat_count, sizeof(uint64_t), cmp_u64);
                iter_p50 = iter_lat_us[(iter_lat_count - 1) * 50 / 100];
                iter_p95 = iter_lat_us[(iter_lat_count - 1) * 95 / 100];
                iter_p99 = iter_lat_us[(iter_lat_count - 1) * 99 / 100];
            }
            iter_elapsed_s = (iter_t1 > iter_t0) ? ((double)(iter_t1 - iter_t0) / 1000000.0) : 1e-9;
            iter_pair_rate = (double)iter_ok / iter_elapsed_s;
            printf("BENCH_ITER idx=%u ok=%" PRIu64 " err=%" PRIu64
                   " err_set_session=%" PRIu64 " err_write=%" PRIu64 " err_read=%" PRIu64 " err_mismatch=%" PRIu64
                   " err_write_enotfound=%" PRIu64 " err_write_ereplay=%" PRIu64 " err_write_elate=%" PRIu64 " err_write_other=%" PRIu64
                   " latency_us_p50=%" PRIu64 " latency_us_p95=%" PRIu64 " latency_us_p99=%" PRIu64
                   " latency_us_mean=%.3f pair_per_sec=%.3f elapsed_s=%.3f\n",
                   it,
                   iter_ok,
                   iter_err,
                   iter_err_set_session,
                   iter_err_write,
                   iter_err_read,
                   iter_err_mismatch,
                   iter_err_write_enotfound,
                   iter_err_write_ereplay,
                   iter_err_write_elate,
                   iter_err_write_other,
                   iter_p50,
                   iter_p95,
                   iter_p99,
                   (iter_lat_count > 0) ? ((double)iter_lat_sum / (double)iter_lat_count) : 0.0,
                   iter_pair_rate,
                   iter_elapsed_s);
        }
        t_all1 = mono_us_now();

        if (lat_count == 0 || t_all1 <= t_all0) {
            free(iter_lat_us);
            free(lat_us);
            printf("FAIL: no valid samples\n");
            return 23;
        }

        qsort(lat_us, (size_t)lat_count, sizeof(uint64_t), cmp_u64);
        p50 = lat_us[(lat_count - 1) * 50 / 100];
        p95 = lat_us[(lat_count - 1) * 95 / 100];
        p99 = lat_us[(lat_count - 1) * 99 / 100];
        elapsed_s = (double)(t_all1 - t_all0) / 1000000.0;
        pair_rate = (double)pair_ok / elapsed_s;
        op_rate = (double)op_ok / elapsed_s;

        printf("BENCH_SUMMARY selected=%u iterations=%u pair_ok=%" PRIu64 " pair_err=%" PRIu64
               " err_set_session=%" PRIu64 " err_write=%" PRIu64 " err_read=%" PRIu64 " err_mismatch=%" PRIu64
               " err_write_enotfound=%" PRIu64 " err_write_ereplay=%" PRIu64 " err_write_elate=%" PRIu64 " err_write_other=%" PRIu64
               " latency_us_p50=%" PRIu64 " latency_us_p95=%" PRIu64 " latency_us_p99=%" PRIu64
               " latency_us_mean=%.3f pair_per_sec=%.3f op_per_sec=%.3f elapsed_s=%.3f\n",
               sel_n,
               iterations,
               pair_ok,
               pair_err,
               err_set_session,
               err_write,
               err_read,
               err_mismatch,
               err_write_enotfound,
               err_write_ereplay,
               err_write_elate,
               err_write_other,
               p50,
               p95,
               p99,
               (double)lat_sum / (double)lat_count,
               pair_rate,
               op_rate,
               elapsed_s);
        free(iter_lat_us);
        free(lat_us);
    } else if (strcmp(op, "bench-cmd-rw-failclose") == 0) {
        uint32_t iterations, round_base, fail_threshold;
        uint32_t inject_uav = 0xffffffffu;
        uint32_t inject_from_iter = 0xffffffffu;
        uint32_t inject_until_iter = 0xffffffffu;
        uint32_t probe_interval = 2;
        uint32_t unfreeze_successes = 1;
        uint64_t t_all0, t_all1;
        uint64_t *lat_us = NULL;
        uint64_t *iter_lat_us = NULL;
        uint32_t *consecutive_fail = NULL;
        uint32_t *probe_success = NULL;
        uint8_t *frozen = NULL;
        uint64_t lat_count = 0;
        uint64_t lat_cap;
        uint64_t pair_ok = 0;
        uint64_t pair_err = 0;
        uint64_t op_ok = 0;
        uint64_t lat_sum = 0;
        uint64_t freeze_events = 0;
        uint64_t unfreeze_events = 0;
        uint64_t probe_attempts = 0;
        uint64_t probe_ok = 0;
        uint64_t frozen_uav = 0;
        uint64_t skipped_frozen = 0;
        uint64_t p50, p95, p99;
        double elapsed_s, pair_rate, op_rate;

        if (argc < 9) {
            usage(argv[0]);
            return 11;
        }
        iterations = (uint32_t)strtoul(argv[6], NULL, 10);
        round_base = (uint32_t)strtoul(argv[7], NULL, 10);
        fail_threshold = (uint32_t)strtoul(argv[8], NULL, 10);
        if (iterations == 0 || sel_n == 0 || fail_threshold == 0) {
            printf("FAIL: iterations/selected/fail_threshold must be > 0\n");
            return 25;
        }
        if (parse_u32_env("FAILCLOSE_INJECT_UAV_ID", &inject_uav, 0xffffffffu) != 0 ||
            parse_u32_env("FAILCLOSE_INJECT_FROM_ITER", &inject_from_iter, 0xffffffffu) != 0 ||
            parse_u32_env("FAILCLOSE_INJECT_UNTIL_ITER", &inject_until_iter, 0xffffffffu) != 0 ||
            parse_u32_env("FAILCLOSE_PROBE_INTERVAL", &probe_interval, 2) != 0 ||
            parse_u32_env("FAILCLOSE_UNFREEZE_SUCCESSES", &unfreeze_successes, 1) != 0) {
            printf("FAIL: invalid FAILCLOSE_INJECT_UAV_ID/FAILCLOSE_INJECT_FROM_ITER\n");
            return 26;
        }
        if (probe_interval == 0 || unfreeze_successes == 0) {
            printf("FAIL: FAILCLOSE_PROBE_INTERVAL and FAILCLOSE_UNFREEZE_SUCCESSES must be > 0\n");
            return 26;
        }

        lat_cap = (uint64_t)iterations * (uint64_t)sel_n;
        lat_us = (uint64_t *)calloc((size_t)lat_cap, sizeof(uint64_t));
        consecutive_fail = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
        probe_success = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
        frozen = (uint8_t *)calloc((size_t)n, 1);
        if (!lat_us || !consecutive_fail || !probe_success || !frozen) {
            free(lat_us);
            free(consecutive_fail);
            free(probe_success);
            free(frozen);
            printf("FAIL: no memory for fail-close bench\n");
            return 27;
        }

        t_all0 = mono_us_now();
        for (uint32_t it = 0; it < iterations; it++) {
            uint64_t iter_t0 = mono_us_now();
            uint64_t iter_t1;
            uint64_t iter_lat_count = 0;
            uint64_t iter_lat_sum = 0;
            uint64_t iter_ok = 0;
            uint64_t iter_err = 0;
            uint64_t iter_skipped = 0;
            uint64_t iter_new_freeze = 0;
            uint64_t iter_probe = 0;
            uint64_t iter_probe_ok = 0;
            uint64_t iter_new_unfreeze = 0;
            uint64_t iter_p50 = 0;
            uint64_t iter_p95 = 0;
            uint64_t iter_p99 = 0;
            double iter_elapsed_s;
            double iter_pair_rate;

            if (!iter_lat_us) {
                iter_lat_us = (uint64_t *)calloc((size_t)sel_n, sizeof(uint64_t));
                if (!iter_lat_us) {
                    free(lat_us);
                    free(consecutive_fail);
                    free(frozen);
                    printf("FAIL: no memory for iter latency samples\n");
                    return 28;
                }
            }

            for (uint32_t i = 0; i < n; i++) {
                uav_cmd_t wr;
                uav_cmd_t rd;
                uint64_t t0, t1;
                uint32_t round_id;

                if (!selected[i])
                    continue;
                if (frozen[i]) {
                    if ((it % probe_interval) == 0) {
                        uav_cmd_t pwr;
                        uav_cmd_t prd;
                        uint32_t round_id_probe = round_base + it;
                        int prc;
                        uint8_t injected = 0;

                        probe_attempts++;
                        iter_probe++;

                        memset(&pwr, 0, sizeof(pwr));
                        pwr.uav_id = rows[i].uav_id;
                        pwr.round_id = round_id_probe;
                        pwr.target_lat = 39.900000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                        pwr.target_lon = 116.400000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                        pwr.target_alt = 120.0 + (double)(rows[i].uav_id % 30u);
                        pwr.speed = 3.0f + (float)(rows[i].uav_id % 5u) * 0.1f;

                        prc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
                        if (prc == FC_RUNTIME_OK) {
                            if (rows[i].uav_id == inject_uav &&
                                it >= inject_from_iter &&
                                (inject_until_iter == 0xffffffffu || it <= inject_until_iter)) {
                                prc = FC_RUNTIME_ENOTFOUND;
                                injected = 1;
                            } else {
                                prc = fc_runtime_client_remote_write(&client, &rows[i].cmd, (const uint8_t *)&pwr, (uint32_t)sizeof(pwr));
                            }
                        }
                        if (prc == FC_RUNTIME_OK) {
                            prc = fc_runtime_client_remote_read(
                                &client, &rows[i].cmd, 0, (uint32_t)sizeof(prd), (uint8_t *)&prd);
                            if (prc == FC_RUNTIME_OK &&
                                prd.round_id == round_id_probe &&
                                fabs(prd.target_alt - pwr.target_alt) <= 1e-6) {
                                probe_success[i]++;
                                probe_ok++;
                                iter_probe_ok++;
                                if (probe_success[i] >= unfreeze_successes) {
                                    frozen[i] = 0;
                                    consecutive_fail[i] = 0;
                                    probe_success[i] = 0;
                                    unfreeze_events++;
                                    iter_new_unfreeze++;
                                    if (frozen_uav > 0)
                                        frozen_uav--;
                                    printf("FAILCLOSE_EVENT unfreeze uav=%u idx=%u iter=%u\n",
                                           rows[i].uav_id, i, it);
                                }
                            } else {
                                probe_success[i] = 0;
                            }
                        } else {
                            probe_success[i] = 0;
                        }
                        if (injected) {
                            continue;
                        }
                    }
                    iter_skipped++;
                    skipped_frozen++;
                    continue;
                }
                round_id = round_base + it;
                memset(&wr, 0, sizeof(wr));
                wr.uav_id = rows[i].uav_id;
                wr.round_id = round_id;
                wr.target_lat = 39.900000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                wr.target_lon = 116.400000 + ((double)(rows[i].uav_id % 100u) * 1e-6);
                wr.target_alt = 120.0 + (double)(rows[i].uav_id % 30u);
                wr.speed = 3.0f + (float)(rows[i].uav_id % 5u) * 0.1f;

                rc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
                if (rc != FC_RUNTIME_OK) {
                    iter_err++;
                    pair_err++;
                    consecutive_fail[i]++;
                    goto maybe_freeze;
                }

                t0 = mono_us_now();
                if (rows[i].uav_id == inject_uav &&
                    it >= inject_from_iter &&
                    (inject_until_iter == 0xffffffffu || it <= inject_until_iter)) {
                    rc = FC_RUNTIME_ENOTFOUND;
                } else {
                    rc = fc_runtime_client_remote_write(&client, &rows[i].cmd, (const uint8_t *)&wr, (uint32_t)sizeof(wr));
                }
                if (rc != FC_RUNTIME_OK) {
                    iter_err++;
                    pair_err++;
                    consecutive_fail[i]++;
                    goto maybe_freeze;
                }
                rc = fc_runtime_client_remote_read(&client, &rows[i].cmd, 0, (uint32_t)sizeof(rd), (uint8_t *)&rd);
                t1 = mono_us_now();
                if (rc != FC_RUNTIME_OK || rd.round_id != round_id || fabs(rd.target_alt - wr.target_alt) > 1e-6) {
                    iter_err++;
                    pair_err++;
                    consecutive_fail[i]++;
                    goto maybe_freeze;
                }

                consecutive_fail[i] = 0;
                iter_ok++;
                pair_ok++;
                op_ok += 2;
                if (lat_count < lat_cap) {
                    lat_us[lat_count++] = (t1 >= t0) ? (t1 - t0) : 0;
                    lat_sum += lat_us[lat_count - 1];
                }
                if (iter_lat_count < sel_n) {
                    iter_lat_us[iter_lat_count++] = (t1 >= t0) ? (t1 - t0) : 0;
                    iter_lat_sum += iter_lat_us[iter_lat_count - 1];
                }
                continue;

maybe_freeze:
                if (!frozen[i] && consecutive_fail[i] >= fail_threshold) {
                    frozen[i] = 1;
                    freeze_events++;
                    frozen_uav++;
                    iter_new_freeze++;
                    printf("FAILCLOSE_EVENT freeze uav=%u idx=%u consec_fail=%u iter=%u\n",
                           rows[i].uav_id, i, consecutive_fail[i], it);
                }
            }

            iter_t1 = mono_us_now();
            if (iter_lat_count > 0) {
                qsort(iter_lat_us, (size_t)iter_lat_count, sizeof(uint64_t), cmp_u64);
                iter_p50 = iter_lat_us[(iter_lat_count - 1) * 50 / 100];
                iter_p95 = iter_lat_us[(iter_lat_count - 1) * 95 / 100];
                iter_p99 = iter_lat_us[(iter_lat_count - 1) * 99 / 100];
            }
            iter_elapsed_s = (iter_t1 > iter_t0) ? ((double)(iter_t1 - iter_t0) / 1000000.0) : 1e-9;
            iter_pair_rate = (double)iter_ok / iter_elapsed_s;
            printf("FAILCLOSE_ITER idx=%u ok=%" PRIu64 " err=%" PRIu64 " skipped=%" PRIu64
                   " new_freeze=%" PRIu64 " new_unfreeze=%" PRIu64
                   " probe=%" PRIu64 " probe_ok=%" PRIu64 " frozen_uav=%" PRIu64
                   " latency_us_p50=%" PRIu64 " latency_us_p95=%" PRIu64 " latency_us_p99=%" PRIu64
                   " latency_us_mean=%.3f pair_per_sec=%.3f elapsed_s=%.3f\n",
                   it,
                   iter_ok,
                   iter_err,
                   iter_skipped,
                   iter_new_freeze,
                   iter_new_unfreeze,
                   iter_probe,
                   iter_probe_ok,
                   frozen_uav,
                   iter_p50,
                   iter_p95,
                   iter_p99,
                   (iter_lat_count > 0) ? ((double)iter_lat_sum / (double)iter_lat_count) : 0.0,
                   iter_pair_rate,
                   iter_elapsed_s);
        }
        t_all1 = mono_us_now();

        if (lat_count == 0 || t_all1 <= t_all0) {
            free(iter_lat_us);
            free(lat_us);
            free(consecutive_fail);
            free(probe_success);
            free(frozen);
            printf("FAIL: no valid samples\n");
            return 29;
        }

        qsort(lat_us, (size_t)lat_count, sizeof(uint64_t), cmp_u64);
        p50 = lat_us[(lat_count - 1) * 50 / 100];
        p95 = lat_us[(lat_count - 1) * 95 / 100];
        p99 = lat_us[(lat_count - 1) * 99 / 100];
        elapsed_s = (double)(t_all1 - t_all0) / 1000000.0;
        pair_rate = (double)pair_ok / elapsed_s;
        op_rate = (double)op_ok / elapsed_s;
        printf("FAILCLOSE_SUMMARY selected=%u iterations=%u fail_threshold=%u"
               " pair_ok=%" PRIu64 " pair_err=%" PRIu64 " frozen_uav=%" PRIu64
               " freeze_events=%" PRIu64 " unfreeze_events=%" PRIu64
               " probe_attempts=%" PRIu64 " probe_ok=%" PRIu64
               " skipped_frozen=%" PRIu64
               " latency_us_p50=%" PRIu64 " latency_us_p95=%" PRIu64 " latency_us_p99=%" PRIu64
               " latency_us_mean=%.3f pair_per_sec=%.3f op_per_sec=%.3f elapsed_s=%.3f\n",
               sel_n,
               iterations,
               fail_threshold,
               pair_ok,
               pair_err,
               frozen_uav,
               freeze_events,
               unfreeze_events,
               probe_attempts,
               probe_ok,
               skipped_frozen,
               p50,
               p95,
               p99,
               (double)lat_sum / (double)lat_count,
               pair_rate,
               op_rate,
               elapsed_s);
        free(iter_lat_us);
        free(lat_us);
        free(consecutive_fail);
        free(probe_success);
        free(frozen);
    } else {
        usage(argv[0]);
        return 12;
    }

    rte_eth_dev_stop(port);
    rte_eth_dev_close(port);
    return 0;
}
