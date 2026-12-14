#ifndef NET_H
#define NET_H

#include <stdint.h>
#include <netinet/in.h>

#define NET_MAX_PAYLOAD 65536

typedef enum {
    NET_REGISTER = 1,
    NET_WELCOME,
    NET_TICK,
    NET_REPORT,
    NET_FRAME,
    NET_STOP,
    NET_REJECT
} NetMsgType;

int net_open_listener(const char *ip, const char *port);
int net_open_connection(const char *ip, const char *port);
int net_make_address(const char *ip, const char *port, struct sockaddr_in *addr);

// Приём: 1 сообщение, 0 закрытие соединения, -1 ошибка
int net_send_msg(int fd, uint32_t type, const void *payload, uint32_t size);
int net_recv_msg(int fd, uint32_t *type, void *payload, uint32_t capacity, uint32_t *size);

#endif
