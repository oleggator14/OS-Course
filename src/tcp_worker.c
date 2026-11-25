// tcp_worker.c - самостоятельный сетевой участник: танк или орудие.
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "sim.h"
#include "net.h"

static void print_tcp_usage(const char *prog) {
    my_print("Использование: %s SERVER_IP PORT tank|gun\n", prog);
    my_print("Пример: %s 127.0.0.1 5000 tank\n", prog);
}

static int receive_msg(int fd, uint32_t *type, Msg *m, uint32_t *size) {
    return net_recv_msg(fd, type, m, sizeof(*m), size);
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_tcp_usage(argv[0]);
        return 0;
    }
    if (argc != 4 || (strcmp(argv[3], "tank") && strcmp(argv[3], "gun"))) {
        print_tcp_usage(argv[0]);
        return 1;
    }
    Role role = !strcmp(argv[3], "tank") ? ROLE_TANK : ROLE_GUN;

    int fd = net_open_connection(argv[1], argv[2]);
    if (fd < 0) {
        my_print("Не удалось подключиться к %s:%s\n", argv[1], argv[2]);
        return 1;
    }

    Msg m = {0};
    m.role = role;
    if (net_send_msg(fd, NET_REGISTER, &m, sizeof(m)) != 0) {
        close(fd);
        return 1;
    }

    uint32_t type, size;
    if (receive_msg(fd, &type, &m, &size) != 1 || type != NET_WELCOME || size != sizeof(m)) {
        my_print("Сервер не подтвердил регистрацию\n");
        close(fd);
        return 1;
    }

    int idx = m.idx, slot = m.slot;
    my_print("%s %d подключён к %s:%s, слот %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1, argv[1],
             argv[2], slot);
    install_signal_handlers();

    static World local;
    int ticks = 0;
    while (keep_running) {
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            break;
        }
        if (receive_msg(fd, &type, &m, &size) != 1) {
            break;
        }
        if (type == NET_STOP) {
            break;
        }
        if (type != NET_TICK || size != sizeof(m)) {
            break;
        }

        memset(&local, 0, sizeof(local));
        local.cfg = m.cfg;
        local.tick = m.tick;
        local.n_tanks = m.n_tanks;
        local.n_guns = m.n_guns;
        memcpy(local.field, m.field, sizeof(local.field));
        memcpy(local.tanks, m.tanks, sizeof(local.tanks));
        memcpy(local.guns, m.guns, sizeof(local.guns));
        local.rng_state[slot] = m.rng;

        if (role == ROLE_TANK) {
            tank_step(&local, idx, slot);
        } else {
            gun_step(&local, idx, slot);
        }
        for (int i = 0; i < local.n_events; i++) {
            my_print("%s\n", local.events[i]);
        }

        memset(&m, 0, sizeof(m));
        m.role = role;
        m.idx = idx;
        m.slot = slot;
        m.tick = local.tick;
        m.rng = local.rng_state[slot];
        m.delta = local.stats;
        memcpy(m.tanks, local.tanks, sizeof(m.tanks));
        memcpy(m.guns, local.guns, sizeof(m.guns));
        for (int i = 0; i < MAX_SHELLS; i++) {
            if (local.shells[i].active) {
                m.fired = 1;
                m.shell = local.shells[i];
                break;
            }
        }
        m.n_events = local.n_events < 4 ? local.n_events : 4;
        for (int i = 0; i < m.n_events; i++) {
            snprintf(m.events[i], EVENT_LEN, "%s", local.events[i]);
        }
        if (net_send_msg(fd, NET_REPORT, &m, sizeof(m)) != 0) {
            break;
        }
        ticks++;
    }

    my_print("%s %d завершает работу, тактов %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1, ticks);
    close(fd);
    return 0;
}
