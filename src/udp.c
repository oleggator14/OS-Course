// udp.c - датаграммы UDP с разбиением крупных сообщений на части.
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sim.h"
#include "udp.h"

#define UDP_MAGIC 0x54465535u
#define UDP_REGISTER_WAIT_MS 300
#define UDP_REGISTER_RETRIES 20

typedef struct {
    uint32_t magic;
    uint32_t type;
    uint32_t message_id;
    uint32_t part_no;
    uint32_t part_count;
    uint32_t total_size;
} UdpHeader;

int udp_same_peer(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    return a->sin_family == b->sin_family && a->sin_port == b->sin_port &&
           a->sin_addr.s_addr == b->sin_addr.s_addr;
}

int udp_open_bound(const char *ip, const char *port) {
    struct sockaddr_in addr;
    if (net_make_address(ip, port, &addr) != 0) {
        return -1;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        my_print("socket UDP: %s\n", strerror(errno));
        return -1;
    }
    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
        bind(fd, (struct sockaddr *) &addr, sizeof(addr)) < 0) {
        my_print("bind UDP %s:%s: %s\n", ip, port, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

int udp_open_client(const char *ip, const char *port, struct sockaddr_in *server) {
    if (net_make_address(ip, port, server) != 0) {
        return -1;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        my_print("socket UDP: %s\n", strerror(errno));
    }
    return fd;
}

int udp_send_msg(int fd, const struct sockaddr_in *peer, uint32_t type, uint32_t message_id,
                 const void *payload, uint32_t size) {
    if (type == 0 || size > NET_MAX_PAYLOAD || (size > 0 && !payload)) {
        errno = EINVAL;
        return -1;
    }
    uint32_t parts = size == 0 ? 1 : (size + UDP_CHUNK_SIZE - 1) / UDP_CHUNK_SIZE;
    unsigned char datagram[sizeof(UdpHeader) + UDP_CHUNK_SIZE];

    for (uint32_t part = 0; part < parts; part++) {
        uint32_t offset = part * UDP_CHUNK_SIZE;
        uint32_t chunk = size - offset;
        if (chunk > UDP_CHUNK_SIZE) {
            chunk = UDP_CHUNK_SIZE;
        }
        UdpHeader header = {htonl(UDP_MAGIC), htonl(type), htonl(message_id), htonl(part), htonl(parts),
                            htonl(size)};
        memcpy(datagram, &header, sizeof(header));
        if (chunk > 0) {
            memcpy(datagram + sizeof(header), (const unsigned char *) payload + offset, chunk);
        }
        ssize_t sent = sendto(fd, datagram, sizeof(header) + chunk, 0, (const struct sockaddr *) peer,
                              sizeof(*peer));
        if (sent != (ssize_t) (sizeof(header) + chunk)) {
            return -1;
        }
    }
    return 0;
}

int udp_register_client(int fd, const struct sockaddr_in *server, UdpReceiver *rx, Role role, Msg *welcome) {
    Msg reg = {0};
    reg.role = role;
    for (int attempt = 0; attempt < UDP_REGISTER_RETRIES && keep_running; attempt++) {
        if (udp_send_msg(fd, server, NET_REGISTER, 1, &reg, sizeof(reg)) != 0) {
            return -1;
        }
        for (int packet = 0; packet < UDP_MAX_PARTS; packet++) {
            struct pollfd pfd = {fd, POLLIN, 0};
            int ready = poll(&pfd, 1, UDP_REGISTER_WAIT_MS);
            if (ready < 0 && errno == EINTR) {
                continue;
            }
            if (ready <= 0) {
                break;
            }
            struct sockaddr_in source;
            uint32_t type, message_id, size;
            int rc = udp_recv_msg(fd, rx, &source, &type, &message_id, welcome, sizeof(*welcome), &size);
            if (rc <= 0 || !udp_same_peer(&source, server)) {
                continue;
            }
            if (type == NET_REJECT) {
                return -1;
            }
            if (type == NET_WELCOME && size == sizeof(*welcome) && welcome->role == (int) role) {
                return 0;
            }
        }
    }
    return -1;
}

static UdpAssembly *find_assembly(UdpReceiver *rx, const struct sockaddr_in *peer, uint32_t type,
                                  uint32_t message_id, uint32_t total_size, uint32_t part_count) {
    UdpAssembly *free_slot = NULL;
    UdpAssembly *oldest = &rx->slots[0];
    for (int i = 0; i < UDP_RX_SLOTS; i++) {
        UdpAssembly *a = &rx->slots[i];
        if (a->used && a->type == type && a->message_id == message_id && udp_same_peer(&a->peer, peer)) {
            if (a->total_size != total_size || a->part_count != part_count) {
                return NULL;
            }
            return a;
        }
        if (!a->used && !free_slot) {
            free_slot = a;
        }
        if (a->stamp < oldest->stamp) {
            oldest = a;
        }
    }

    UdpAssembly *a = free_slot ? free_slot : oldest;
    memset(a, 0, sizeof(*a));
    a->used = 1;
    a->peer = *peer;
    a->type = type;
    a->message_id = message_id;
    a->total_size = total_size;
    a->part_count = part_count;
    return a;
}

int udp_recv_msg(int fd, UdpReceiver *rx, struct sockaddr_in *peer, uint32_t *type, uint32_t *message_id,
                 void *payload, uint32_t capacity, uint32_t *size) {
    unsigned char datagram[sizeof(UdpHeader) + UDP_CHUNK_SIZE];
    struct sockaddr_in source;
    socklen_t source_len = sizeof(source);
    ssize_t n = recvfrom(fd, datagram, sizeof(datagram), 0, (struct sockaddr *) &source, &source_len);
    if (n < 0) {
        return errno == EINTR ? 0 : -1;
    }
    if (n < (ssize_t) sizeof(UdpHeader) || source_len != sizeof(source)) {
        return -1;
    }

    UdpHeader header;
    memcpy(&header, datagram, sizeof(header));
    uint32_t magic = ntohl(header.magic);
    uint32_t msg_type = ntohl(header.type);
    uint32_t id = ntohl(header.message_id);
    uint32_t part = ntohl(header.part_no);
    uint32_t parts = ntohl(header.part_count);
    uint32_t total = ntohl(header.total_size);
    uint32_t expected_parts = total == 0 ? 1 : (total + UDP_CHUNK_SIZE - 1) / UDP_CHUNK_SIZE;
    uint32_t chunk = (uint32_t) n - sizeof(UdpHeader);
    uint32_t expected_chunk = total == 0 ? 0 : total - part * UDP_CHUNK_SIZE;
    if (expected_chunk > UDP_CHUNK_SIZE) {
        expected_chunk = UDP_CHUNK_SIZE;
    }
    if (magic != UDP_MAGIC || msg_type == 0 || total > NET_MAX_PAYLOAD || parts != expected_parts ||
        parts > UDP_MAX_PARTS || part >= parts || chunk != expected_chunk) {
        return -1;
    }

    UdpAssembly *a = find_assembly(rx, &source, msg_type, id, total, parts);
    if (!a) {
        return -1;
    }
    a->stamp = ++rx->stamp;
    if (!a->seen[part]) {
        a->seen[part] = 1;
        a->received++;
        if (chunk > 0) {
            memcpy(a->data + part * UDP_CHUNK_SIZE, datagram + sizeof(UdpHeader), chunk);
        }
    }
    if (a->received < a->part_count) {
        return 0;
    }
    if (a->total_size > capacity || (a->total_size > 0 && !payload)) {
        a->used = 0;
        errno = EMSGSIZE;
        return -1;
    }

    *peer = a->peer;
    *type = a->type;
    *message_id = a->message_id;
    *size = a->total_size;
    if (a->total_size > 0) {
        memcpy(payload, a->data, a->total_size);
    }
    a->used = 0;
    return 1;
}
