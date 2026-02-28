#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "runtime_ctrl_tcp.h"

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    const char *ip = "172.17.0.12";
    int port = 39091;
    int sec = 10;
    int fd;
    struct sockaddr_in sa;
    uint32_t epoch = 0;
    uint64_t ok = 0;
    uint64_t err = 0;
    double t0;
    double now;

    if (argc > 1)
        ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);
    if (argc > 3)
        sec = atoi(argv[3]);

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &sa.sin_addr) != 1) {
        printf("bad ip: %s\n", ip);
        close(fd);
        return 2;
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        perror("connect");
        close(fd);
        return 3;
    }

    t0 = now_sec();
    while (1) {
        struct fc_ctrl_tcp_req req;
        struct fc_ctrl_tcp_resp resp;
        int op = (epoch & 1u) ? FC_CTRL_TCP_OP_QUERY : FC_CTRL_TCP_OP_COMMIT;
        now = now_sec();
        if ((int)(now - t0) >= sec)
            break;

        memset(&req, 0, sizeof(req));
        req.magic = FC_CTRL_TCP_MAGIC;
        req.version = FC_CTRL_TCP_VERSION;
        req.op = (uint16_t)op;
        req.session_id = 1;
        req.generation = 1;
        req.epoch_id = epoch;
        req.req_id = 0x80000000u + epoch;
        req.region_id = 1;
        req.region_size = 1024 * 1024;
        req.vaddr = 0;
        req.end_chunk = 255;
        req.total_chunks = 256;

        if (send(fd, &req, sizeof(req), 0) != (ssize_t)sizeof(req)) {
            err++;
            continue;
        }
        if (recv(fd, &resp, sizeof(resp), MSG_WAITALL) != (ssize_t)sizeof(resp)) {
            err++;
            continue;
        }
        if (resp.magic == FC_CTRL_TCP_MAGIC && resp.version == FC_CTRL_TCP_VERSION &&
            resp.op == req.op && resp.status == 0) {
            ok++;
        } else {
            err++;
        }
        epoch++;
    }

    now = now_sec() - t0;
    printf("ctrl tcp ip=%s:%d sec=%d ok=%" PRIu64 " err=%" PRIu64 " rate=%.0f ops/s\n",
           ip, port, sec, ok, err, now > 0 ? (double)ok / now : 0.0);
    close(fd);
    return 0;
}
