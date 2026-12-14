#ifndef UDP_H
#define UDP_H

#include <netinet/in.h>
#include <stdint.h>
#include "net.h"
#include "sim.h"

#define UDP_CHUNK_SIZE 1200
#define UDP_MAX_PARTS ((NET_MAX_PAYLOAD + UDP_CHUNK_SIZE - 1) / UDP_CHUNK_SIZE)
#define UDP_RX_SLOTS 16

typedef struct {
    int used;
    struct sockaddr_in peer;
    uint32_t type, message_id, total_size, part_count, received;
    uint64_t stamp;
    unsigned char seen[UDP_MAX_PARTS];
    unsigned char data[NET_MAX_PAYLOAD];
} UdpAssembly;

typedef struct {
    uint64_t stamp;
    UdpAssembly slots[UDP_RX_SLOTS];
} UdpReceiver;

int udp_open_bound(const char *ip, const char *port);
int udp_open_client(const char *ip, const char *port, struct sockaddr_in *server);
int udp_same_peer(const struct sockaddr_in *a, const struct sockaddr_in *b);
int udp_send_msg(int fd, const struct sockaddr_in *peer, uint32_t type, uint32_t message_id,
                 const void *payload, uint32_t size);
int udp_register_client(int fd, const struct sockaddr_in *server, UdpReceiver *rx, Role role, Msg *welcome);

// Приём: 1 целое сообщение, 0 часть сообщения, -1 ошибка или неверная датаграмма
int udp_recv_msg(int fd, UdpReceiver *rx, struct sockaddr_in *peer, uint32_t *type, uint32_t *message_id,
                 void *payload, uint32_t capacity, uint32_t *size);

#endif
