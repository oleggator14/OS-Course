// udp_server.c - координатор поля для ненадёжного датаграммного транспорта.
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "sim.h"
#include "udp.h"

#define UDP_WAIT_MS 250
#define UDP_RETRIES 4
#define MAX_OBSERVERS 4
#define OBSERVER_TIMEOUT_MS 1500

typedef struct {
    int active;
    struct sockaddr_in addr;
} WorkerPeer;

typedef struct {
    int active;
    int64_t last_seen_ms;
    struct sockaddr_in addr;
} ObserverPeer;

static void print_udp_usage(const char *prog) {
    my_print("Использование: %s BIND_IP PORT [опции моделирования]\n", prog);
    my_print("Пример: %s 0.0.0.0 5001 --config tests/duel.conf\n", prog);
}

static int find_peer(const WorkerPeer peers[], int count, const struct sockaddr_in *addr) {
    for (int i = 0; i < count; i++) {
        if (peers[i].active && udp_same_peer(&peers[i].addr, addr)) {
            return i;
        }
    }
    return -1;
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void expire_observers(ObserverPeer observers[]) {
    int64_t now = now_ms();
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observers[i].active && now - observers[i].last_seen_ms > OBSERVER_TIMEOUT_MS) {
            observers[i].active = 0;
            my_print("Наблюдатель %d отключён\n", i + 1);
        }
    }
}

static int find_observer(const ObserverPeer observers[], const struct sockaddr_in *addr) {
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observers[i].active && udp_same_peer(&observers[i].addr, addr)) {
            return i;
        }
    }
    return -1;
}

static int send_observer_frame(int fd, const World *w, const struct sockaddr_in *addr, uint32_t message_id) {
    Frame frame;
    network_make_frame(w, &frame);
    return udp_send_msg(fd, addr, NET_FRAME, message_id, &frame, sizeof(frame));
}

static void register_observer(World *w, int fd, ObserverPeer observers[], const struct sockaddr_in *source,
                              uint32_t message_id, uint32_t *frame_id) {
    expire_observers(observers);
    int slot = find_observer(observers, source);
    if (slot >= 0) {
        observers[slot].last_seen_ms = now_ms();
        if (message_id == 1) {
            Msg welcome = {.role = ROLE_OBSERVER, .slot = slot};
            udp_send_msg(fd, source, NET_WELCOME, message_id, &welcome, sizeof(welcome));
        }
        return;
    }
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (!observers[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        udp_send_msg(fd, source, NET_REJECT, message_id, NULL, 0);
        return;
    }

    observers[slot].active = 1;
    observers[slot].addr = *source;
    observers[slot].last_seen_ms = now_ms();
    Msg welcome = {.role = ROLE_OBSERVER, .slot = slot};
    if (udp_send_msg(fd, source, NET_WELCOME, message_id, &welcome, sizeof(welcome)) != 0 ||
        send_observer_frame(fd, w, source, ++*frame_id) != 0) {
        observers[slot].active = 0;
        return;
    }
    my_print("Зарегистрирован наблюдатель %d\n", slot + 1);
}

static int send_welcome(int fd, const World *w, const WorkerPeer *peer, int slot, uint32_t message_id) {
    Msg welcome = {0};
    welcome.role = slot < w->n_tanks ? ROLE_TANK : ROLE_GUN;
    welcome.idx = welcome.role == ROLE_TANK ? slot : slot - w->n_tanks;
    welcome.slot = slot;
    welcome.cfg = w->cfg;
    return udp_send_msg(fd, &peer->addr, NET_WELCOME, message_id, &welcome, sizeof(welcome));
}

static int register_workers(World *w, int fd, UdpReceiver *rx, WorkerPeer peers[], ObserverPeer observers[],
                            uint32_t *frame_id) {
    while (keep_running && w->registered < w->n_workers) {
        struct pollfd pfd = {fd, POLLIN, 0};
        int ready = poll(&pfd, 1, UDP_WAIT_MS);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (ready == 0) {
            continue;
        }

        struct sockaddr_in source;
        uint32_t type, message_id, size;
        Msg reg;
        int rc = udp_recv_msg(fd, rx, &source, &type, &message_id, &reg, sizeof(reg), &size);
        if (rc <= 0) {
            continue;
        }
        if (type != NET_REGISTER || size != sizeof(reg)) {
            udp_send_msg(fd, &source, NET_REJECT, message_id, NULL, 0);
            continue;
        }
        if (reg.role == ROLE_OBSERVER) {
            register_observer(w, fd, observers, &source, message_id, frame_id);
            continue;
        }
        if (reg.role != ROLE_TANK && reg.role != ROLE_GUN) {
            udp_send_msg(fd, &source, NET_REJECT, message_id, NULL, 0);
            continue;
        }

        int slot = find_peer(peers, w->n_workers, &source);
        if (slot >= 0) {
            send_welcome(fd, w, &peers[slot], slot, message_id);
            continue;
        }
        if (reg.role == ROLE_TANK && w->reg_tanks < w->n_tanks) {
            slot = w->reg_tanks++;
        } else if (reg.role == ROLE_GUN && w->reg_guns < w->n_guns) {
            slot = w->n_tanks + w->reg_guns++;
        } else {
            udp_send_msg(fd, &source, NET_REJECT, message_id, NULL, 0);
            continue;
        }

        peers[slot].active = 1;
        peers[slot].addr = source;
        if (send_welcome(fd, w, &peers[slot], slot, message_id) != 0) {
            return -1;
        }
        w->registered++;
        int idx = slot < w->n_tanks ? slot : slot - w->n_tanks;
        my_print("Зарегистрирован %s %d, слот %d -- всего %d из %d\n",
                 slot < w->n_tanks ? "танк" : "орудие", idx + 1, slot, w->registered, w->n_workers);
    }
    return w->registered == w->n_workers ? 0 : -1;
}

static int send_missing_ticks(int fd, const World *w, const WorkerPeer peers[], const Msg ticks[],
                              const int reported[], uint32_t message_id) {
    for (int slot = 0; slot < w->n_workers; slot++) {
        if (!reported[slot] && udp_send_msg(fd, &peers[slot].addr, NET_TICK, message_id, &ticks[slot],
                                            sizeof(ticks[slot])) != 0) {
            return -1;
        }
    }
    return 0;
}

static int collect_reports(World *w, int fd, UdpReceiver *rx, const WorkerPeer peers[], ObserverPeer observers[],
                           uint32_t *frame_id) {
    Msg ticks[MAX_WORKERS];
    int reported[MAX_WORKERS] = {0};
    uint32_t tick_message_id = (uint32_t) w->tick + 1;
    for (int slot = 0; slot < w->n_workers; slot++) {
        network_make_tick(w, slot, &ticks[slot]);
    }
    if (send_missing_ticks(fd, w, peers, ticks, reported, tick_message_id) != 0) {
        return -1;
    }

    int left = w->n_workers;
    int retries = 0;
    while (keep_running && left > 0) {
        struct pollfd pfd = {fd, POLLIN, 0};
        int ready = poll(&pfd, 1, UDP_WAIT_MS);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (ready == 0) {
            if (retries++ >= UDP_RETRIES) {
                for (int slot = 0; slot < w->n_workers; slot++) {
                    if (!reported[slot]) {
                        my_print("Участник слота %d не ответил за такт %d\n", slot, w->tick);
                        add_event(w, "Координатор: потерян участник слота %d", slot);
                    }
                }
                return -1;
            }
            if (send_missing_ticks(fd, w, peers, ticks, reported, tick_message_id) != 0) {
                return -1;
            }
            continue;
        }

        struct sockaddr_in source;
        uint32_t type, message_id, size;
        Msg report;
        int rc = udp_recv_msg(fd, rx, &source, &type, &message_id, &report, sizeof(report), &size);
        if (rc <= 0) {
            continue;
        }
        if (type == NET_REGISTER && size == sizeof(report) && report.role == ROLE_OBSERVER) {
            register_observer(w, fd, observers, &source, message_id, frame_id);
            continue;
        }
        int slot = find_peer(peers, w->n_workers, &source);
        if (slot < 0) {
            continue;
        }
        if (type == NET_REGISTER && size == sizeof(report)) {
            send_welcome(fd, w, &peers[slot], slot, message_id);
            continue;
        }
        if (type != NET_REPORT || size != sizeof(report)) {
            continue;
        }
        if (report.tick < w->tick || (reported[slot] && report.tick == w->tick)) {
            my_print("Повтор отчёта слота %d за такт %d проигнорирован\n", slot, report.tick);
            continue;
        }
        if (!network_report_valid(w, &report, slot)) {
            my_print("Некорректный отчёт участника слота %d\n", slot);
            return -1;
        }
        network_apply_report(w, &report);
        reported[slot] = 1;
        left--;
        retries = 0;
    }
    return left == 0 ? 0 : -1;
}

static void send_observers(int fd, const World *w, ObserverPeer observers[], uint32_t *frame_id) {
    expire_observers(observers);
    Frame frame;
    network_make_frame(w, &frame);
    uint32_t message_id = ++*frame_id;
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observers[i].active &&
            udp_send_msg(fd, &observers[i].addr, NET_FRAME, message_id, &frame, sizeof(frame)) != 0) {
            observers[i].active = 0;
            my_print("Наблюдатель %d отключён\n", i + 1);
        }
    }
}

static void stop_workers(int fd, const World *w, const WorkerPeer peers[]) {
    for (int repeat = 0; repeat < 3; repeat++) {
        for (int slot = 0; slot < w->n_workers; slot++) {
            if (peers[slot].active) {
                udp_send_msg(fd, &peers[slot].addr, NET_STOP, UINT32_MAX, NULL, 0);
            }
        }
    }
}

static void stop_observers(int fd, const ObserverPeer observers[]) {
    for (int repeat = 0; repeat < 3; repeat++) {
        for (int i = 0; i < MAX_OBSERVERS; i++) {
            if (observers[i].active) {
                udp_send_msg(fd, &observers[i].addr, NET_STOP, UINT32_MAX, NULL, 0);
            }
        }
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_udp_usage(argv[0]);
        return 0;
    }
    if (argc < 3) {
        print_udp_usage(argv[0]);
        return 1;
    }

    Config cfg;
    config_defaults(&cfg);
    char *sim_argv[argc - 1];
    sim_argv[0] = argv[0];
    for (int i = 3; i < argc; i++) {
        sim_argv[i - 2] = argv[i];
    }
    int rc = config_parse_args(&cfg, argc - 2, sim_argv);
    if (rc != 0) {
        return rc > 0 ? 0 : 1;
    }

    int fd = udp_open_bound(argv[1], argv[2]);
    if (fd < 0) {
        return 1;
    }
    install_signal_handlers();

    static World world;
    World *w = &world;
    world_init(w, &cfg);
    WorkerPeer peers[MAX_WORKERS] = {0};
    ObserverPeer observers[MAX_OBSERVERS] = {0};
    uint32_t frame_id = 0;
    static UdpReceiver receiver;

    my_print("=== UDP-координатор поля %s:%s ===\n", argv[1], argv[2]);
    config_print(&cfg);
    my_print("Ожидаются участники: танков %d, орудий %d\n", w->n_tanks, w->n_guns);

    int network_ok = register_workers(w, fd, &receiver, peers, observers, &frame_id) == 0;
    while (keep_running && network_ok) {
        w->n_events = 0;
        if (collect_reports(w, fd, &receiver, peers, observers, &frame_id) != 0) {
            network_ok = 0;
            break;
        }
        update_shells(w);
        w->tick++;
        draw_field(w);
        int ended = check_natural_end(w);
        send_observers(fd, w, observers, &frame_id);
        if (ended) {
            break;
        }
        sleep_ms(w->cfg.tick_delay_ms);
    }

    if (w->end_reason == END_NONE) {
        w->end_reason = keep_running && !network_ok ? END_CONNECTION_LOST : END_INTERRUPTED;
        send_observers(fd, w, observers, &frame_id);
    }
    stop_workers(fd, w, peers);
    stop_observers(fd, observers);
    close(fd);

    my_print("\n=== Симуляция завершена ===\n");
    my_print("Режим: UDP-сервер и независимые клиенты\n");
    my_print("Причина: %s\n", end_reason_text(w->end_reason));
    print_stats(w);
    write_log(w, "UDP-сервер и независимые клиенты");
    return network_ok || !keep_running ? 0 : 1;
}
