// udp_observer.c - независимый наблюдатель UDP.
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "sim.h"
#include "udp.h"

#define OBSERVER_REFRESH_MS 500

static void print_udp_usage(const char *prog) {
    my_print("Использование: %s SERVER_IP PORT\n", prog);
    my_print("Пример: %s 127.0.0.1 5001\n", prog);
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_udp_usage(argv[0]);
        return 0;
    }
    if (argc != 3) {
        print_udp_usage(argv[0]);
        return 1;
    }

    struct sockaddr_in server;
    int fd = udp_open_client(argv[1], argv[2], &server);
    if (fd < 0) {
        return 1;
    }
    install_signal_handlers();
    static UdpReceiver receiver;
    Msg welcome;
    if (udp_register_client(fd, &server, &receiver, ROLE_OBSERVER, &welcome) != 0) {
        my_print("Сервер не принял наблюдателя\n");
        close(fd);
        return 1;
    }
    my_print("Наблюдатель подключён по UDP к %s:%s, слот %d\n", argv[1], argv[2], welcome.slot + 1);

    int finished = 0;
    uint32_t refresh_id = 2;
    int64_t next_refresh = now_ms() + OBSERVER_REFRESH_MS;
    while (keep_running) {
        int64_t now = now_ms();
        if (now >= next_refresh) {
            Msg refresh = {.role = ROLE_OBSERVER};
            if (udp_send_msg(fd, &server, NET_REGISTER, refresh_id++, &refresh, sizeof(refresh)) != 0) {
                break;
            }
            next_refresh = now + OBSERVER_REFRESH_MS;
        }
        int timeout = (int) (next_refresh - now_ms());
        if (timeout < 0) {
            timeout = 0;
        }

        struct pollfd pfd = {fd, POLLIN, 0};
        int ready = poll(&pfd, 1, timeout);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }

        struct sockaddr_in source;
        uint32_t type, message_id, size;
        static Frame frame;
        int rc = udp_recv_msg(fd, &receiver, &source, &type, &message_id, &frame, sizeof(frame), &size);
        if (rc <= 0 || !udp_same_peer(&source, &server)) {
            continue;
        }
        if (type == NET_STOP) {
            break;
        }
        if (type == NET_REJECT) {
            break;
        }
        if (type == NET_FRAME && size == sizeof(frame) && network_show_frame(&frame)) {
            finished = 1;
            break;
        }
    }
    close(fd);
    return finished ? 0 : 1;
}
