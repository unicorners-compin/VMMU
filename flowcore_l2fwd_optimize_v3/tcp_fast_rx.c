#include <arpa/inet.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *bind_ip = "0.0.0.0";
    int port = 40020;
    int fd = -1;
    int cfd = -1;
    struct sockaddr_in sa;
    uint8_t buf[64 * 1024];
    uint64_t total = 0;

    if (argc > 1)
        bind_ip = argv[1];
    if (argc > 2)
        port = atoi(argv[2]);

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return 1;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, bind_ip, &sa.sin_addr) != 1) {
        close(fd);
        return 2;
    }
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return 3;
    }
    if (listen(fd, 4) < 0) {
        close(fd);
        return 4;
    }
    cfd = accept(fd, NULL, NULL);
    if (cfd < 0) {
        close(fd);
        return 5;
    }
    for (;;) {
        ssize_t n = recv(cfd, buf, sizeof(buf), 0);
        if (n < 0)
            break;
        if (n == 0)
            break;
        total += (uint64_t)n;
    }
    printf("tcp_fast_rx total_bytes=%" PRIu64 "\n", total);
    close(cfd);
    close(fd);
    return 0;
}
