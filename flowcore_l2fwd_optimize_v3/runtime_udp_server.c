#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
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

static volatile sig_atomic_t g_stop = 0;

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

int main(int argc, char **argv)
{
    const char *bind_ip = "0.0.0.0";
    int port = 39090;
    int fd;
    struct sockaddr_in addr;
    char *lcore_env;
    char lcore_arg[16];
    char *eal_argv[] = {"rt-udp-server", "--no-huge", "--no-pci", "--no-shconf", "-l", lcore_arg, "-n", "1"};
    uint8_t pkt[FC_RUNTIME_PAYLOAD_LEN];
    uint64_t rx_pkts = 0, tx_pkts = 0, rx_bytes = 0, tx_bytes = 0;
    double t0;
    double last;

    if (argc > 1)
        bind_ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);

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

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    t0 = now_sec();
    last = t0;
    printf("runtime_udp_server listen %s:%d lcore=%s\n", bind_ip, port, lcore_arg);

    while (!g_stop) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        ssize_t n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&peer, &plen);
        int should_reply;
        double t;
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("recvfrom");
            break;
        }
        if (n != FC_RUNTIME_PAYLOAD_LEN)
            continue;
        if (!fc_runtime_is_packet(pkt, (uint16_t)n))
            continue;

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

        t = now_sec();
        if (t - last >= 1.0) {
            double dt = t - t0;
            printf("server rx=%" PRIu64 " tx=%" PRIu64 " avg_rx=%.3f Gbps avg_tx=%.3f Gbps\n",
                   rx_pkts, tx_pkts,
                   (double)rx_bytes * 8.0 / dt / 1e9,
                   (double)tx_bytes * 8.0 / dt / 1e9);
            last = t;
        }
    }

    close(fd);
    fc_runtime_fini();
    return 0;
}
