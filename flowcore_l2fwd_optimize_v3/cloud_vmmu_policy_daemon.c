#include <arpa/inet.h>
#include <netinet/in.h>
#include <rte_eal.h>
#include <rte_ether.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "runtime.h"
#include "runtime_client.h"
#include "runtime_dpdk_transport.h"

#define MAX_UAV 512u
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

static int parse_u32_env(const char *name, uint32_t *out, uint32_t defval)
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
    if (!end || *end != '\0' || n > 0xfffffffful) {
        return -1;
    }
    *out = (uint32_t)n;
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

static int load_map(const char *path, map_row_t *rows, uint32_t *out_n)
{
    FILE *fp = fopen(path, "r");
    char line[1024];
    uint32_t n = 0;

    if (!fp) {
        perror("fopen map");
        return -1;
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
        map_row_t *r;
        int m;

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
        if (m != 15 || n >= MAX_UAV) {
            continue;
        }

        r = &rows[n++];
        memset(r, 0, sizeof(*r));
        r->uav_id = uav_id;
        if (hex_to_ip16(ip_hex, r->state.peer_ip) != 0) {
            continue;
        }
        memcpy(r->cmd.peer_ip, r->state.peer_ip, 16);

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

static void calc_cmd(const uav_state_t *s, uav_cmd_t *c)
{
    c->uav_id = s->uav_id;
    c->round_id = s->round_id;
    c->target_lat = s->lat + 0.00014;
    c->target_lon = s->lon + ((s->uav_id % 2u) ? -0.0001 : 0.0001);
    c->target_alt = (s->battery > 25.0f) ? 120.0 : 80.0;
    c->speed = (s->battery > 50.0f) ? 2.0f : 1.0f;
}

int main(int argc, char **argv)
{
    const char *transport = getenv("CLOUD_EDGE_TRANSPORT");
    int use_dpdk = transport && strcmp(transport, "dpdk") == 0;
    const char *edge_ip = "10.77.0.11";
    uint16_t edge_port = 39090;
    const char *map_path = "/home/zyren/VMMU/tmp/cloud_edge_map.csv";
    uint32_t loops = 300;
    uint32_t interval_ms = 100;

    struct fc_runtime_dpdk_transport dpdk;
    struct fc_runtime_dpdk_transport_cfg dpdk_cfg;
    struct rte_mempool *dpdk_mp = NULL;
    struct rte_ether_addr dst_mac;
    struct rte_ether_addr src_mac;
    struct fc_runtime_client client;
    map_row_t rows[MAX_UAV];
    uint32_t n = 0;
    uint64_t ok_writes = 0;
    uint64_t read_err = 0;
    uint64_t write_err = 0;
    uint64_t frozen_skip = 0;
    uint64_t freeze_events = 0;
    uint64_t unfreeze_events = 0;
    uint64_t probe_attempts = 0;
    uint64_t probe_ok = 0;
    int rc = 0;
    uint32_t fail_threshold = 3;
    uint32_t probe_interval = 2;
    uint32_t unfreeze_successes = 1;
    uint32_t inject_uav = 0xffffffffu;
    uint32_t inject_from_round = 0xffffffffu;
    uint32_t inject_until_round = 0xffffffffu;
    uint8_t *frozen = NULL;
    uint32_t *consecutive_fail = NULL;
    uint32_t *probe_success = NULL;
    uint32_t frozen_uav = 0;
    const char *metrics_path = getenv("POLICY_METRICS_PATH");
    const char *events_path = getenv("POLICY_EVENTS_PATH");
    FILE *metrics_fp = NULL;
    FILE *events_fp = NULL;

    if (argc > 1) {
        edge_ip = argv[1];
    }
    if (argc > 2) {
        edge_port = (uint16_t)strtoul(argv[2], NULL, 10);
    }
    if (argc > 3) {
        map_path = argv[3];
    }
    if (argc > 4) {
        loops = (uint32_t)strtoul(argv[4], NULL, 10);
    }
    if (argc > 5) {
        interval_ms = (uint32_t)strtoul(argv[5], NULL, 10);
    }

    if (!use_dpdk) {
        printf("FAIL: CLOUD_EDGE_TRANSPORT must be dpdk\n");
        return 2;
    }
    {
        uint16_t port = 0, rxq = 0, txq = 0;
        char lcore_arg[16];
        char *lcore_env;
        char *base_argv[] = {"cloud-vmmu-policy", "--no-huge", "--no-shconf", "--no-telemetry", "-l", lcore_arg, "-n", "1"};
        char *argv_buf[FC_EAL_ARGV_MAX];
        char *extra_dup = NULL;
        const char *extra = getenv("VMMU_DPDK_EAL_ARGS");
        int eal_argc;

        if (parse_u16_env("VMMU_DPDK_PORT", &port, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_RXQ", &rxq, 0) != 0 ||
            parse_u16_env("VMMU_DPDK_TXQ", &txq, 0) != 0) {
            printf("FAIL: invalid VMMU_DPDK_PORT/RXQ/TXQ\n");
            return 2;
        }
        if (parse_mac_env("VMMU_DPDK_DST_MAC", &dst_mac) != 0) {
            printf("FAIL: VMMU_DPDK_DST_MAC is required in dpdk mode\n");
            return 3;
        }
        lcore_env = getenv("BENCH_LCORE");
        if (lcore_env && lcore_env[0] != '\0') {
            snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
        } else {
            snprintf(lcore_arg, sizeof(lcore_arg), "1");
        }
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
            "cloud_vmmu_policy_mp", 8192, 256, 0, RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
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
    }

    if (load_map(map_path, rows, &n) != 0 || n == 0) {
        printf("FAIL: load_map path=%s\n", map_path);
        return 5;
    }
    if (metrics_path && metrics_path[0] != '\0') {
        metrics_fp = fopen(metrics_path, "w");
        if (!metrics_fp) {
            perror("fopen POLICY_METRICS_PATH");
        } else {
            fprintf(metrics_fp,
                    "phase,round,ok_writes,read_err,write_err,frozen_uav,frozen_skip,freeze_events,unfreeze_events,probe_attempts,probe_ok\n");
            fflush(metrics_fp);
        }
    }
    if (events_path && events_path[0] != '\0') {
        events_fp = fopen(events_path, "w");
        if (!events_fp) {
            perror("fopen POLICY_EVENTS_PATH");
        }
    }
    if (parse_u32_env("POLICY_FAILCLOSE_THRESHOLD", &fail_threshold, 3) != 0 ||
        parse_u32_env("POLICY_FAILCLOSE_PROBE_INTERVAL", &probe_interval, 2) != 0 ||
        parse_u32_env("POLICY_FAILCLOSE_UNFREEZE_SUCCESSES", &unfreeze_successes, 1) != 0 ||
        parse_u32_env("POLICY_FAILCLOSE_INJECT_UAV_ID", &inject_uav, 0xffffffffu) != 0 ||
        parse_u32_env("POLICY_FAILCLOSE_INJECT_FROM_ROUND", &inject_from_round, 0xffffffffu) != 0 ||
        parse_u32_env("POLICY_FAILCLOSE_INJECT_UNTIL_ROUND", &inject_until_round, 0xffffffffu) != 0) {
        printf("FAIL: invalid POLICY_FAILCLOSE_* env\n");
        return 9;
    }
    if (fail_threshold == 0 || probe_interval == 0 || unfreeze_successes == 0) {
        printf("FAIL: POLICY_FAILCLOSE_* must be > 0\n");
        return 9;
    }
    frozen = (uint8_t *)calloc((size_t)n, 1);
    consecutive_fail = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
    probe_success = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
    if (!frozen || !consecutive_fail || !probe_success) {
        free(frozen);
        free(consecutive_fail);
        free(probe_success);
        printf("FAIL: no memory for fail-close state\n");
        return 10;
    }

    for (uint32_t round = 0; round < loops; round++) {
        for (uint32_t i = 0; i < n; i++) {
            uav_state_t s;
            uav_cmd_t c;
            int read_rc;
            int write_rc;

            if (frozen[i]) {
                if ((round % probe_interval) != 0) {
                    frozen_skip++;
                    continue;
                }
                probe_attempts++;
            }

            rc = fc_runtime_client_set_session(&client, rows[i].state.session_id);
            if (rc != FC_RUNTIME_OK) {
                read_err++;
                consecutive_fail[i]++;
                goto maybe_freeze;
            }

            memset(&s, 0, sizeof(s));
            read_rc = fc_runtime_client_remote_read(&client, &rows[i].state, 0, (uint32_t)sizeof(s), (uint8_t *)&s);
            if (read_rc != FC_RUNTIME_OK) {
                read_err++;
                consecutive_fail[i]++;
                goto maybe_freeze;
            }
            calc_cmd(&s, &c);
            rc = fc_runtime_client_set_session(&client, rows[i].cmd.session_id);
            if (rc != FC_RUNTIME_OK) {
                write_err++;
                consecutive_fail[i]++;
                goto maybe_freeze;
            }
            if (rows[i].uav_id == inject_uav &&
                round >= inject_from_round &&
                (inject_until_round == 0xffffffffu || round <= inject_until_round)) {
                write_rc = FC_RUNTIME_ENOTFOUND;
            } else {
                write_rc = fc_runtime_client_remote_write(&client, &rows[i].cmd, (const uint8_t *)&c, (uint32_t)sizeof(c));
            }
            if (write_rc != FC_RUNTIME_OK) {
                write_err++;
                consecutive_fail[i]++;
                goto maybe_freeze;
            }

            consecutive_fail[i] = 0;
            if (frozen[i]) {
                probe_success[i]++;
                probe_ok++;
                if (probe_success[i] >= unfreeze_successes) {
                    frozen[i] = 0;
                    probe_success[i] = 0;
                    if (frozen_uav > 0) {
                        frozen_uav--;
                    }
                    unfreeze_events++;
                    printf("FAILCLOSE_EVENT unfreeze uav=%u round=%u\n", rows[i].uav_id, round);
                    if (events_fp) {
                        fprintf(events_fp,
                                "{\"type\":\"failclose_unfreeze\",\"uav_id\":%u,\"round\":%u,\"consec_fail\":0,"
                                "\"ok_writes\":%" PRIu64 ",\"read_err\":%" PRIu64 ",\"write_err\":%" PRIu64 ","
                                "\"frozen_uav\":%u,\"probe_attempts\":%" PRIu64 ",\"probe_ok\":%" PRIu64 "}\n",
                                rows[i].uav_id,
                                round,
                                ok_writes,
                                read_err,
                                write_err,
                                frozen_uav,
                                probe_attempts,
                                probe_ok);
                        fflush(events_fp);
                    }
                }
            } else {
                probe_success[i] = 0;
            }
            ok_writes++;
            continue;

maybe_freeze:
            probe_success[i] = 0;
            if (!frozen[i] && consecutive_fail[i] >= fail_threshold) {
                frozen[i] = 1;
                frozen_uav++;
                freeze_events++;
                printf("FAILCLOSE_EVENT freeze uav=%u round=%u consec_fail=%u\n",
                       rows[i].uav_id,
                       round,
                       consecutive_fail[i]);
                if (events_fp) {
                    fprintf(events_fp,
                            "{\"type\":\"failclose_freeze\",\"uav_id\":%u,\"round\":%u,\"consec_fail\":%u,"
                            "\"ok_writes\":%" PRIu64 ",\"read_err\":%" PRIu64 ",\"write_err\":%" PRIu64 ","
                            "\"frozen_uav\":%u,\"probe_attempts\":%" PRIu64 ",\"probe_ok\":%" PRIu64 "}\n",
                            rows[i].uav_id,
                            round,
                            consecutive_fail[i],
                            ok_writes,
                            read_err,
                            write_err,
                            frozen_uav,
                            probe_attempts,
                            probe_ok);
                    fflush(events_fp);
                }
            }
        }

        if ((round % 20u) == 0) {
            printf("progress: round=%u/%u ok_writes=%" PRIu64
                   " read_err=%" PRIu64 " write_err=%" PRIu64
                   " frozen_uav=%u frozen_skip=%" PRIu64
                   " freeze_events=%" PRIu64 " unfreeze_events=%" PRIu64
                   " probe_attempts=%" PRIu64 " probe_ok=%" PRIu64 "\n",
                   round,
                   loops,
                   ok_writes,
                   read_err,
                   write_err,
                   frozen_uav,
                   frozen_skip,
                   freeze_events,
                   unfreeze_events,
                   probe_attempts,
                   probe_ok);
            fflush(stdout);
            if (metrics_fp) {
                fprintf(metrics_fp,
                        "progress,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                        round,
                        ok_writes,
                        read_err,
                        write_err,
                        frozen_uav,
                        frozen_skip,
                        freeze_events,
                        unfreeze_events,
                        probe_attempts,
                        probe_ok);
                fflush(metrics_fp);
            }
            if (events_fp) {
                fprintf(events_fp,
                        "{\"type\":\"progress\",\"round\":%u,\"ok_writes\":%" PRIu64
                        ",\"read_err\":%" PRIu64 ",\"write_err\":%" PRIu64
                        ",\"frozen_uav\":%u,\"frozen_skip\":%" PRIu64
                        ",\"freeze_events\":%" PRIu64 ",\"unfreeze_events\":%" PRIu64
                        ",\"probe_attempts\":%" PRIu64 ",\"probe_ok\":%" PRIu64 "}\n",
                        round,
                        ok_writes,
                        read_err,
                        write_err,
                        frozen_uav,
                        frozen_skip,
                        freeze_events,
                        unfreeze_events,
                        probe_attempts,
                        probe_ok);
                fflush(events_fp);
            }
        }
        usleep(interval_ms * 1000u);
    }

    printf("RESULT: OK\n");
    printf("METRIC transport=dpdk\n");
    printf("METRIC map_path=%s\n", map_path);
    printf("METRIC uav_count=%u\n", n);
    printf("METRIC loops=%u\n", loops);
    printf("METRIC ok_writes=%" PRIu64 "\n", ok_writes);
    printf("METRIC read_err=%" PRIu64 "\n", read_err);
    printf("METRIC write_err=%" PRIu64 "\n", write_err);
    printf("METRIC frozen_uav=%u\n", frozen_uav);
    printf("METRIC frozen_skip=%" PRIu64 "\n", frozen_skip);
    printf("METRIC freeze_events=%" PRIu64 "\n", freeze_events);
    printf("METRIC unfreeze_events=%" PRIu64 "\n", unfreeze_events);
    printf("METRIC probe_attempts=%" PRIu64 "\n", probe_attempts);
    printf("METRIC probe_ok=%" PRIu64 "\n", probe_ok);
    if (metrics_fp) {
        fprintf(metrics_fp,
                "summary,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                loops,
                ok_writes,
                read_err,
                write_err,
                frozen_uav,
                frozen_skip,
                freeze_events,
                unfreeze_events,
                probe_attempts,
                probe_ok);
        fflush(metrics_fp);
        fclose(metrics_fp);
    }
    if (events_fp) {
        fprintf(events_fp,
                "{\"type\":\"summary\",\"round\":%u,\"ok_writes\":%" PRIu64
                ",\"read_err\":%" PRIu64 ",\"write_err\":%" PRIu64
                ",\"frozen_uav\":%u,\"frozen_skip\":%" PRIu64
                ",\"freeze_events\":%" PRIu64 ",\"unfreeze_events\":%" PRIu64
                ",\"probe_attempts\":%" PRIu64 ",\"probe_ok\":%" PRIu64 "}\n",
                loops,
                ok_writes,
                read_err,
                write_err,
                frozen_uav,
                frozen_skip,
                freeze_events,
                unfreeze_events,
                probe_attempts,
                probe_ok);
        fflush(events_fp);
        fclose(events_fp);
    }
    free(frozen);
    free(consecutive_fail);
    free(probe_success);
    if (use_dpdk) {
        uint16_t port;
        if (parse_u16_env("VMMU_DPDK_PORT", &port, 0) == 0) {
            rte_eth_dev_stop(port);
            rte_eth_dev_close(port);
        }
    }
    return 0;
}
