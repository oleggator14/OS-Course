// udp_worker.c - самостоятельный участник UDP: танк или орудие.
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "sim.h"
#include "udp.h"

#define UDP_IDLE_LIMIT 10

static void print_udp_usage(const char *prog) {
    my_print("Использование: %s SERVER_IP PORT tank|gun\n", prog);
    my_print("Пример: %s 127.0.0.1 5001 tank\n", prog);
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_udp_usage(argv[0]);
        return 0;
    }
    if (argc != 4 || (strcmp(argv[3], "tank") && strcmp(argv[3], "gun"))) {
        print_udp_usage(argv[0]);
        return 1;
    }
    Role role = !strcmp(argv[3], "tank") ? ROLE_TANK : ROLE_GUN;
    struct sockaddr_in server;
    int fd = udp_open_client(argv[1], argv[2], &server);
    if (fd < 0) {
        return 1;
    }
    install_signal_handlers();
    static UdpReceiver receiver;

    Msg welcome;
    if (udp_register_client(fd, &server, &receiver, role, &welcome) != 0) {
        my_print("Сервер не подтвердил регистрацию\n");
        close(fd);
        return 1;
    }
    int idx = welcome.idx, slot = welcome.slot;
    my_print("%s %d подключён по UDP к %s:%s, слот %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1,
             argv[1], argv[2], slot);

    int ticks = 0, last_tick = -1, idle = 0;
    Msg cached_report;
    while (keep_running && idle < UDP_IDLE_LIMIT) {
        struct pollfd pfd = {fd, POLLIN, 0};
        int ready = poll(&pfd, 1, 1000);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            idle++;
            continue;
        }
        idle = 0;

        struct sockaddr_in source;
        uint32_t type, message_id, size;
        Msg tick;
        int rc = udp_recv_msg(fd, &receiver, &source, &type, &message_id, &tick, sizeof(tick), &size);
        if (rc <= 0 || !udp_same_peer(&source, &server)) {
            continue;
        }
        if (type == NET_STOP) {
            break;
        }
        if (type != NET_TICK || size != sizeof(tick) || tick.slot != slot) {
            continue;
        }
        if (tick.tick == last_tick) {
            my_print("Повтор снимка такта %d, отчёт отправлен повторно\n", tick.tick);
            udp_send_msg(fd, &server, NET_REPORT, message_id, &cached_report, sizeof(cached_report));
            continue;
        }
        if (tick.tick < last_tick) {
            continue;
        }

        network_make_report(&tick, role, idx, slot, &cached_report);
        for (int i = 0; i < cached_report.n_events; i++) {
            my_print("%s\n", cached_report.events[i]);
        }
        if (udp_send_msg(fd, &server, NET_REPORT, message_id, &cached_report, sizeof(cached_report)) != 0) {
            break;
        }
        last_tick = tick.tick;
        ticks++;
    }

    my_print("%s %d завершает работу, тактов %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1, ticks);
    close(fd);
    return idle < UDP_IDLE_LIMIT ? 0 : 1;
}
