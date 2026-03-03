#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <rte_eal.h>

#include "runtime.h"
#include "runtime_ctrl_tcp.h"

static volatile sig_atomic_t g_stop = 0;
static int g_drop_write_pct = 0;

static void on_sigint(int signo)
{
    (void)signo;
    g_stop = 1;
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void print_runtime_stats_line(void)
{
    struct fc_runtime_stats st;
    fc_runtime_get_stats(&st);
    printf("runtime replay stats: req_total=%" PRIu64
           " replay_total=%" PRIu64
           " replay_late_total=%" PRIu64
           " replay_write=%" PRIu64
           " replay_late_write=%" PRIu64
           " replay_free=%" PRIu64
           " replay_commit=%" PRIu64
           " replay_query=%" PRIu64
           " sessions_used=%" PRIu64
           " sessions_with_replay=%" PRIu64
           " max_replay_sid=%u"
           " max_replay_count=%" PRIu64 "\n",
           st.req_total, st.replay_total, st.replay_late_total,
           st.replay_by_opcode[FC_RUNTIME_OP_WRITE],
           st.replay_late_by_opcode[FC_RUNTIME_OP_WRITE],
           st.replay_by_opcode[FC_RUNTIME_OP_FREE],
           st.replay_by_opcode[FC_RUNTIME_OP_COMMIT],
           st.replay_by_opcode[FC_RUNTIME_OP_QUERY],
           st.session_used, st.session_with_replay,
           st.max_replay_session_id, st.max_replay_session_count);
}

int main(int argc, char **argv)
{
    const char *bind_ip = "0.0.0.0";
    int port = 39090;
    int fd;
    int ctrl_fd = -1;
    int ctrl_cli_fd = -1;
    int ctrl_port = 39091;
    struct sockaddr_in addr;
    struct sockaddr_in ctrl_addr;
    char *lcore_env;
    char *drop_env;
    char lcore_arg[16];
    char *eal_argv[] = {"rt-udp-server", "--no-huge", "--no-pci", "--no-shconf", "-l", lcore_arg, "-n", "1"};
    uint8_t pkt[FC_RUNTIME_PAYLOAD_LEN];
    uint64_t rx_pkts = 0, tx_pkts = 0, rx_bytes = 0, tx_bytes = 0;
    double t0;
    double last;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);

    if (argc > 1)
        bind_ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);
    if (argc > 3)
        ctrl_port = atoi(argv[3]);

    lcore_env = getenv("BENCH_LCORE");
    if (lcore_env && lcore_env[0] != '\0')
        snprintf(lcore_arg, sizeof(lcore_arg), "%s", lcore_env);
    else
        snprintf(lcore_arg, sizeof(lcore_arg), "74");

    if (rte_eal_init((int)(sizeof(eal_argv) / sizeof(eal_argv[0])), eal_argv) < 0) {
        printf("FAIL: rte_eal_init\n");
        return 1;
    }

    if (fc_runtime_init(8ULL * 1024ULL * 1024ULL, 0) != 0) {
        printf("FAIL: fc_runtime_init\n");
        return 2;
    }

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        fc_runtime_fini();
        return 3;
    }
    {
        int sz = 16 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        printf("FAIL: invalid bind ip: %s\n", bind_ip);
        close(fd);
        fc_runtime_fini();
        return 4;
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        fc_runtime_fini();
        return 5;
    }

    ctrl_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (ctrl_fd >= 0) {
        int yes = 1;
        setsockopt(ctrl_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        memset(&ctrl_addr, 0, sizeof(ctrl_addr));
        ctrl_addr.sin_family = AF_INET;
        ctrl_addr.sin_port = htons((uint16_t)ctrl_port);
        ctrl_addr.sin_addr = addr.sin_addr;
        if (bind(ctrl_fd, (struct sockaddr *)&ctrl_addr, sizeof(ctrl_addr)) < 0 ||
            listen(ctrl_fd, 8) < 0) {
            close(ctrl_fd);
            ctrl_fd = -1;
        }
    }

    drop_env = getenv("FC_DROP_WRITE_PCT");
    if (drop_env) {
        int v = atoi(drop_env);
        if (v > 0 && v <= 100)
            g_drop_write_pct = v;
    }

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    srand((unsigned)time(NULL));
    t0 = now_sec();
    last = t0;
    printf("runtime_udp_server listen %s:%d ctrl_tcp=%d lcore=%s drop_write_pct=%d\n",
           bind_ip, port, ctrl_port, lcore_arg, g_drop_write_pct);

    while (!g_stop) {
        struct pollfd pfd[3];
        nfds_t nfds = 0;
        double t;
        int pr;

        pfd[nfds].fd = fd;
        pfd[nfds].events = POLLIN;
        nfds++;
        if (ctrl_fd >= 0) {
            pfd[nfds].fd = ctrl_fd;
            pfd[nfds].events = POLLIN;
            nfds++;
        }
        if (ctrl_cli_fd >= 0) {
            pfd[nfds].fd = ctrl_cli_fd;
            pfd[nfds].events = POLLIN;
            nfds++;
        }

        pr = poll(pfd, nfds, 1000);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }
        if (pr == 0)
            continue;

        for (nfds_t i = 0; i < nfds; i++) {
            if ((pfd[i].revents & POLLIN) == 0)
                continue;
            if (pfd[i].fd == fd) {
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                ssize_t n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&peer, &plen);
                int should_reply;
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    perror("recvfrom");
                    g_stop = 1;
                    break;
                }
                if (n != FC_RUNTIME_PAYLOAD_LEN || !fc_runtime_is_packet(pkt, (uint16_t)n))
                    continue;
                if (g_drop_write_pct > 0) {
                    const struct fc_runtime_hdr *h = (const struct fc_runtime_hdr *)pkt;
                    if (h->opcode == FC_RUNTIME_OP_WRITE_UNRELIABLE) {
                        if ((rand() % 100) < g_drop_write_pct)
                            continue;
                    }
                }
                rx_pkts++;
                rx_bytes += (uint64_t)n;
                should_reply = fc_runtime_handle(pkt, (uint16_t)n);
                if (should_reply) {
                    ssize_t s = sendto(fd, pkt, (size_t)n, 0, (struct sockaddr *)&peer, plen);
                    if (s == n) {
                        tx_pkts++;
                        tx_bytes += (uint64_t)s;
                    }
                }
            } else if (ctrl_fd >= 0 && pfd[i].fd == ctrl_fd) {
                int cfd = accept(ctrl_fd, NULL, NULL);
                if (cfd >= 0) {
                    if (ctrl_cli_fd >= 0)
                        close(ctrl_cli_fd);
                    ctrl_cli_fd = cfd;
                }
            } else if (ctrl_cli_fd >= 0 && pfd[i].fd == ctrl_cli_fd) {
                struct fc_ctrl_tcp_req req;
                struct fc_ctrl_tcp_resp resp;
                struct fc_runtime_ctrl_result out;
                ssize_t n = recv(ctrl_cli_fd, &req, sizeof(req), MSG_WAITALL);
                if (n != (ssize_t)sizeof(req)) {
                    close(ctrl_cli_fd);
                    ctrl_cli_fd = -1;
                    continue;
                }
                memset(&resp, 0, sizeof(resp));
                resp.magic = FC_CTRL_TCP_MAGIC;
                resp.version = FC_CTRL_TCP_VERSION;
                resp.op = req.op;
                resp.session_id = req.session_id;
                resp.generation = req.generation;
                resp.region_id = req.region_id;
                resp.epoch_id = req.epoch_id;
                if (req.magic != FC_CTRL_TCP_MAGIC || req.version != FC_CTRL_TCP_VERSION ||
                    (req.op != FC_CTRL_TCP_OP_COMMIT && req.op != FC_CTRL_TCP_OP_QUERY)) {
                    resp.status = -1;
                } else {
                    memset(&out, 0, sizeof(out));
                    if (req.op == FC_CTRL_TCP_OP_COMMIT) {
                        resp.status = fc_runtime_ctrl_commit(req.region_id, req.generation,
                                                             req.end_chunk, &out);
                    } else {
                        resp.status = fc_runtime_ctrl_query(req.region_id, req.generation, &out);
                    }
                    resp.contiguous_chunks = out.contiguous_chunks;
                    resp.highest_seen_chunk = out.highest_seen_chunk;
                    resp.total_chunks = out.total_chunks;
                    resp.received_chunks = out.received_chunks;
                    resp.missing_nr = out.missing_nr;
                    for (uint16_t mi = 0; mi < out.missing_nr && mi < 16; mi++) {
                        resp.missing[mi].start_chunk = out.missing[mi].start_chunk;
                        resp.missing[mi].end_chunk = out.missing[mi].end_chunk;
                    }
                }
                if (send(ctrl_cli_fd, &resp, sizeof(resp), 0) != (ssize_t)sizeof(resp)) {
                    close(ctrl_cli_fd);
                    ctrl_cli_fd = -1;
                }
            }
        }

        t = now_sec();
        if (t - last >= 1.0) {
            double dt = t - t0;
            printf("server rx=%" PRIu64 " tx=%" PRIu64 " avg_rx=%.3f Gbps avg_tx=%.3f Gbps\n",
                   rx_pkts, tx_pkts,
                   (double)rx_bytes * 8.0 / dt / 1e9,
                   (double)tx_bytes * 8.0 / dt / 1e9);
            print_runtime_stats_line();
            last = t;
        }
    }

    close(fd);
    if (ctrl_cli_fd >= 0)
        close(ctrl_cli_fd);
    if (ctrl_fd >= 0)
        close(ctrl_fd);
    print_runtime_stats_line();
    fc_runtime_fini();
    return 0;
}
