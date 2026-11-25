// tcp_observer.c - клиент комплексного отображения состояния симуляции.
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "sim.h"
#include "net.h"

static void print_tcp_usage(const char *prog) {
    my_print("Использование: %s SERVER_IP PORT\n", prog);
    my_print("Пример: %s 127.0.0.1 5000\n", prog);
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_tcp_usage(argv[0]);
        return 0;
    }
    if (argc != 3) {
        print_tcp_usage(argv[0]);
        return 1;
    }
    int fd = net_open_connection(argv[1], argv[2]);
    if (fd < 0) {
        my_print("Не удалось подключиться к %s:%s\n", argv[1], argv[2]);
        return 1;
    }

    Msg reg = {0};
    reg.role = ROLE_OBSERVER;
    if (net_send_msg(fd, NET_REGISTER, &reg, sizeof(reg)) != 0) {
        close(fd);
        return 1;
    }

    uint32_t type, size;
    if (net_recv_msg(fd, &type, &reg, sizeof(reg), &size) != 1 || type != NET_WELCOME || size != sizeof(reg)) {
        my_print("Сервер не принял наблюдателя\n");
        close(fd);
        return 1;
    }

    my_print("Наблюдатель подключён к %s:%s\n", argv[1], argv[2]);
    static Frame frame;
    static World local;
    int finished = 0;
    while (net_recv_msg(fd, &type, &frame, sizeof(frame), &size) == 1) {
        if (type == NET_STOP) {
            break;
        }
        if (type != NET_FRAME || size != sizeof(frame)) {
            close(fd);
            return 1;
        }
        memset(&local, 0, sizeof(local));
        local.cfg = frame.cfg;
        local.cfg.quiet = 0;
        local.tick = frame.tick;
        local.end_reason = frame.end_reason;
        local.n_tanks = frame.n_tanks;
        local.n_guns = frame.n_guns;
        local.stats = frame.stats;
        local.n_events = frame.n_events;
        memcpy(local.field, frame.field, sizeof(local.field));
        memcpy(local.tanks, frame.tanks, sizeof(local.tanks));
        memcpy(local.guns, frame.guns, sizeof(local.guns));
        memcpy(local.shells, frame.shells, sizeof(local.shells));
        memcpy(local.events, frame.events, sizeof(local.events));
        draw_field(&local);
        if (local.end_reason != END_NONE) {
            my_print("\nПричина завершения: %s\n", end_reason_text(local.end_reason));
            print_stats(&local);
            finished = 1;
            break;
        }
    }
    close(fd);
    return finished ? 0 : 1;
}
