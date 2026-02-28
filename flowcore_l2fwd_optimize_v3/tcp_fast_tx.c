#include <arpa/inet.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    const char *ip = "172.17.0.12";
    int port = 40020;
    uint32_t total_bytes = 64u * 1024u * 1024u;
    int chunk = 65536;
    int fd;
    struct sockaddr_in sa;
    uint8_t *buf;
    uint64_t sent = 0;
    double t0;

    if (argc > 1)
        ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);
    if (argc > 3)
        total_bytes = (uint32_t)strtoul(argv[3], NULL, 10);
    if (argc > 4)
        chunk = atoi(argv[4]);
    if (chunk <= 0)
        chunk = 65536;

    buf = (uint8_t *)malloc((size_t)chunk);
    if (!buf)
        return 1;
    for (int i = 0; i < chunk; i++)
        buf[i] = (uint8_t)(i & 0xff);

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        free(buf);
        return 2;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &sa.sin_addr) != 1) {
        close(fd);
        free(buf);
        return 3;
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        free(buf);
        return 4;
    }

    t0 = now_sec();
    while (sent < total_bytes) {
        uint32_t left = total_bytes - (uint32_t)sent;
        uint32_t nsend = left > (uint32_t)chunk ? (uint32_t)chunk : left;
        ssize_t n = send(fd, buf, nsend, 0);
        if (n <= 0) {
            close(fd);
            free(buf);
            return 5;
        }
        sent += (uint64_t)n;
    }
    shutdown(fd, SHUT_WR);
    close(fd);
    {
        double dt = now_sec() - t0;
        double gbps = (double)sent * 8.0 / dt / 1e9;
        printf("tcp_fast_tx bytes=%u time=%.6f throughput=%.3f Gbps\n", total_bytes, dt, gbps);
    }
    free(buf);
    return 0;
}
