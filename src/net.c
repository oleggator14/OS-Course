// net.c - общие операции TCP для сервера, участников и наблюдателей.
#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sim.h"
#include "net.h"

#define NET_BACKLOG 16

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// Заполняет адрес сокета и одновременно проверяет параметры запуска
int net_make_address(const char *ip, const char *port, struct sockaddr_in *addr) {
    char *end = NULL;
    errno = 0;
    long value = strtol(port, &end, 10);
    if (errno != 0 || end == port || *end != '\0' || value < 1 || value > 65535) {
        my_print("Порт должен быть числом от 1 до 65535 (получено '%s')\n", port);
        return -1;
    }

    memset(addr, 0, sizeof(*addr));
    addr->sin_family = AF_INET;
    addr->sin_port = htons((unsigned short) value);
    if (inet_pton(AF_INET, ip, &addr->sin_addr) != 1) {
        my_print("Некорректный IPv4-адрес '%s'\n", ip);
        return -1;
    }
    return 0;
}

int net_open_listener(const char *ip, const char *port) {
    struct sockaddr_in addr;
    if (net_make_address(ip, port, &addr) != 0) {
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        my_print("socket: %s\n", strerror(errno));
        return -1;
    }

    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        my_print("setsockopt: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    if (bind(fd, (struct sockaddr *) &addr, sizeof(addr)) < 0) {
        my_print("bind %s:%s: %s\n", ip, port, strerror(errno));
        close(fd);
        return -1;
    }
    if (listen(fd, NET_BACKLOG) < 0) {
        my_print("listen: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

int net_open_connection(const char *ip, const char *port) {
    struct sockaddr_in addr;
    if (net_make_address(ip, port, &addr) != 0) {
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int send_all(int fd, const void *data, size_t size) {
    const char *p = data;
    while (size > 0) {
        ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        p += n;
        size -= (size_t) n;
    }
    return 0;
}

static int recv_all(int fd, void *data, size_t size) {
    char *p = data;
    size_t received = 0;
    while (received < size) {
        ssize_t n = recv(fd, p + received, size - received, 0);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return received == 0 ? 0 : -1;
        }
        received += (size_t) n;
    }
    return 1;
}

int net_send_msg(int fd, uint32_t type, const void *payload, uint32_t size) {
    if (type == 0 || size > NET_MAX_PAYLOAD || (size > 0 && !payload)) {
        errno = EINVAL;
        return -1;
    }
    uint32_t header[2] = {htonl(type), htonl(size)};
    if (send_all(fd, header, sizeof(header)) != 0) {
        return -1;
    }
    return size == 0 || send_all(fd, payload, size) == 0 ? 0 : -1;
}

int net_recv_msg(int fd, uint32_t *type, void *payload, uint32_t capacity, uint32_t *size) {
    uint32_t header[2];
    int rc = recv_all(fd, header, sizeof(header));
    if (rc <= 0) {
        return rc;
    }

    *type = ntohl(header[0]);
    *size = ntohl(header[1]);
    if (*type == 0 || *size > NET_MAX_PAYLOAD || *size > capacity || (*size > 0 && !payload)) {
        errno = EMSGSIZE;
        return -1;
    }
    if (*size == 0) {
        return 1;
    }
    return recv_all(fd, payload, *size) == 1 ? 1 : -1;
}
