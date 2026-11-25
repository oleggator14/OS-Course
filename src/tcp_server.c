// tcp_server.c - координатор поля для сетевого варианта ДЗ4.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sim.h"
#include "net.h"

#define MAX_OBSERVERS 4

static void print_tcp_usage(const char *prog) {
    my_print("Использование: %s BIND_IP PORT [опции моделирования]\n", prog);
    my_print("Пример: %s 0.0.0.0 5000 --config tests/duel.conf\n", prog);
}

// Координатор проверяет ход до изменения общего состояния
static int move_ok(const World *w, const Tank *old_t, const Tank *new_t) {
    int dx = new_t->x - old_t->x, dy = new_t->y - old_t->y;
    if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx && dy)) {
        return 0;
    }
    if (new_t->x < 0 || new_t->x >= w->cfg.field_w || new_t->y < 0 || new_t->y >= w->cfg.field_h ||
        w->field[new_t->y][new_t->x] != CELL_EMPTY) {
        return 0;
    }
    for (int i = 0; i < w->n_tanks; i++) {
        const Tank *t = &w->tanks[i];
        if (t->id != old_t->id && t->alive && t->x == new_t->x && t->y == new_t->y) {
            return 0;
        }
    }
    return 1;
}

static int receive_msg(int fd, uint32_t expected, Msg *m) {
    uint32_t type, size;
    int rc = net_recv_msg(fd, &type, m, sizeof(*m), &size);
    return rc == 1 && type == expected && size == sizeof(*m) ? 0 : -1;
}

static int send_frame(World *w, int fd) {
    Frame frame = {0};
    frame.cfg = w->cfg;
    frame.tick = w->tick;
    frame.end_reason = w->end_reason;
    frame.n_tanks = w->n_tanks;
    frame.n_guns = w->n_guns;
    frame.stats = w->stats;
    frame.n_events = w->n_events;
    memcpy(frame.field, w->field, sizeof(frame.field));
    memcpy(frame.tanks, w->tanks, sizeof(frame.tanks));
    memcpy(frame.guns, w->guns, sizeof(frame.guns));
    memcpy(frame.shells, w->shells, sizeof(frame.shells));
    memcpy(frame.events, w->events, sizeof(frame.events));
    return net_send_msg(fd, NET_FRAME, &frame, sizeof(frame));
}

static int register_observer(World *w, int fd, int observer_fd[]) {
    int slot = -1;
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observer_fd[i] < 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        net_send_msg(fd, NET_REJECT, NULL, 0);
        close(fd);
        return -1;
    }

    Msg welcome = {0};
    welcome.role = ROLE_OBSERVER;
    if (net_send_msg(fd, NET_WELCOME, &welcome, sizeof(welcome)) != 0 || send_frame(w, fd) != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    observer_fd[slot] = fd;
    my_print("Зарегистрирован наблюдатель %d\n", slot + 1);
    return 0;
}

static void accept_observer(World *w, int listener, int observer_fd[]) {
    int fd = accept(listener, NULL, NULL);
    if (fd < 0) {
        return;
    }
    Msg reg = {0};
    if (receive_msg(fd, NET_REGISTER, &reg) != 0 || reg.role != ROLE_OBSERVER) {
        net_send_msg(fd, NET_REJECT, NULL, 0);
        close(fd);
        return;
    }
    register_observer(w, fd, observer_fd);
}

static int register_workers(World *w, int listener, int worker_fd[], int observer_fd[]) {
    while (keep_running && w->registered < w->n_workers) {
        struct pollfd pfd = {listener, POLLIN, 0};
        if (poll(&pfd, 1, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }

        Msg reg = {0};
        if (receive_msg(fd, NET_REGISTER, &reg) != 0) {
            close(fd);
            continue;
        }

        if (reg.role == ROLE_OBSERVER) {
            register_observer(w, fd, observer_fd);
            continue;
        }

        int idx, slot;
        if (reg.role == ROLE_TANK && w->reg_tanks < w->n_tanks) {
            idx = w->reg_tanks;
            slot = idx;
        } else if (reg.role == ROLE_GUN && w->reg_guns < w->n_guns) {
            idx = w->reg_guns;
            slot = w->n_tanks + idx;
        } else {
            net_send_msg(fd, NET_REJECT, NULL, 0);
            close(fd);
            continue;
        }

        Msg welcome = {0};
        welcome.role = reg.role;
        welcome.idx = idx;
        welcome.slot = slot;
        welcome.cfg = w->cfg;
        if (net_send_msg(fd, NET_WELCOME, &welcome, sizeof(welcome)) != 0) {
            close(fd);
            continue;
        }

        worker_fd[slot] = fd;
        if (reg.role == ROLE_TANK) {
            w->reg_tanks++;
        } else {
            w->reg_guns++;
        }
        w->registered++;
        my_print("Зарегистрирован %s %d, слот %d -- всего %d из %d\n",
                 reg.role == ROLE_TANK ? "танк" : "орудие", idx + 1, slot, w->registered, w->n_workers);
    }
    return w->registered == w->n_workers ? 0 : -1;
}

static int send_tick(World *w, int worker_fd[]) {
    Msg m = {0};
    m.tick = w->tick;
    m.cfg = w->cfg;
    m.n_tanks = w->n_tanks;
    m.n_guns = w->n_guns;
    memcpy(m.field, w->field, sizeof(m.field));
    memcpy(m.tanks, w->tanks, sizeof(m.tanks));
    memcpy(m.guns, w->guns, sizeof(m.guns));

    for (int slot = 0; slot < w->n_workers; slot++) {
        m.slot = slot;
        m.rng = w->rng_state[slot];
        if (net_send_msg(worker_fd[slot], NET_TICK, &m, sizeof(m)) != 0) {
            return -1;
        }
    }
    return 0;
}

static void apply_report(World *w, const Msg *m) {
    int accepted = 1;
    if (m->role == ROLE_TANK) {
        Tank *tank = &w->tanks[m->idx];
        if (tank->alive && move_ok(w, tank, &m->tanks[m->idx])) {
            *tank = m->tanks[m->idx];
            w->stats.tank_moves += m->delta.tank_moves;
        } else if (tank->alive) {
            add_event(w, "Координатор: ход танка %d отклонён", tank->id);
            accepted = 0;
        }
    } else {
        int shell_slot = -1;
        if (m->fired) {
            for (int i = 0; i < MAX_SHELLS; i++) {
                if (!w->shells[i].active) {
                    shell_slot = i;
                    break;
                }
            }
        }
        if (m->fired && shell_slot < 0) {
            add_event(w, "Координатор: выстрел орудия %d отклонён, нет места для снаряда", m->idx + 1);
            accepted = 0;
        } else {
            w->guns[m->idx] = m->guns[m->idx];
            if (m->fired) {
                w->shells[shell_slot] = m->shell;
            }
            w->stats.observations += m->delta.observations;
            w->stats.shots_fired += m->delta.shots_fired;
        }
    }

    w->rng_state[m->slot] = m->rng;
    if (accepted) {
        for (int i = 0; i < m->n_events && i < 4; i++) {
            add_event(w, "%s", m->events[i]);
        }
    }
}

static int collect_reports(World *w, int listener, int worker_fd[], int observer_fd[]) {
    struct pollfd pfd[MAX_WORKERS + 1];
    for (int i = 0; i < w->n_workers; i++) {
        pfd[i].fd = worker_fd[i];
        pfd[i].events = POLLIN;
        pfd[i].revents = 0;
    }
    pfd[w->n_workers].fd = listener;
    pfd[w->n_workers].events = POLLIN;
    pfd[w->n_workers].revents = 0;

    int left = w->n_workers;
    while (keep_running && left > 0) {
        if (poll(pfd, w->n_workers + 1, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        for (int slot = 0; slot < w->n_workers; slot++) {
            if (pfd[slot].events == 0) {
                continue;
            }
            if (pfd[slot].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                return -1;
            }
            if (!(pfd[slot].revents & POLLIN)) {
                continue;
            }

            Msg m = {0};
            if (receive_msg(worker_fd[slot], NET_REPORT, &m) != 0) {
                return -1;
            }
            int role = slot < w->n_tanks ? ROLE_TANK : ROLE_GUN;
            int idx = role == ROLE_TANK ? slot : slot - w->n_tanks;
            if (m.slot != slot || m.role != role || m.idx != idx || m.tick != w->tick) {
                return -1;
            }
            apply_report(w, &m);
            pfd[slot].events = 0;
            left--;
        }
        if (pfd[w->n_workers].revents & POLLIN) {
            accept_observer(w, listener, observer_fd);
        }
    }
    return left == 0 ? 0 : -1;
}

static void send_observers(World *w, int observer_fd[]) {
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observer_fd[i] >= 0 && send_frame(w, observer_fd[i]) != 0) {
            close(observer_fd[i]);
            observer_fd[i] = -1;
            my_print("Наблюдатель %d отключён\n", i + 1);
        }
    }
}

static void stop_clients(World *w, int worker_fd[], int observer_fd[]) {
    for (int i = 0; i < w->n_workers; i++) {
        if (worker_fd[i] >= 0) {
            net_send_msg(worker_fd[i], NET_STOP, NULL, 0);
            close(worker_fd[i]);
        }
    }
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        if (observer_fd[i] >= 0) {
            net_send_msg(observer_fd[i], NET_STOP, NULL, 0);
            close(observer_fd[i]);
        }
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print_tcp_usage(argv[0]);
        return 0;
    }
    if (argc < 3) {
        print_tcp_usage(argv[0]);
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

    int listener = net_open_listener(argv[1], argv[2]);
    if (listener < 0) {
        return 1;
    }
    install_signal_handlers();

    static World world;
    World *w = &world;
    world_init(w, &cfg);
    int worker_fd[MAX_WORKERS];
    for (int i = 0; i < MAX_WORKERS; i++) {
        worker_fd[i] = -1;
    }
    int observer_fd[MAX_OBSERVERS];
    for (int i = 0; i < MAX_OBSERVERS; i++) {
        observer_fd[i] = -1;
    }

    my_print("=== TCP-координатор поля %s:%s ===\n", argv[1], argv[2]);
    config_print(&cfg);
    my_print("Ожидаются участники: танков %d, орудий %d\n", w->n_tanks, w->n_guns);

    int network_ok = register_workers(w, listener, worker_fd, observer_fd) == 0;
    while (keep_running && network_ok) {
        w->n_events = 0;
        if (send_tick(w, worker_fd) != 0 || collect_reports(w, listener, worker_fd, observer_fd) != 0) {
            network_ok = 0;
            break;
        }

        update_shells(w);
        w->tick++;
        draw_field(w);
        send_observers(w, observer_fd);
        if (check_natural_end(w)) {
            break;
        }
        sleep_ms(w->cfg.tick_delay_ms);
    }

    if (w->end_reason == END_NONE) {
        w->end_reason = keep_running && !network_ok ? END_CONNECTION_LOST : END_INTERRUPTED;
    }

    send_observers(w, observer_fd);
    stop_clients(w, worker_fd, observer_fd);
    close(listener);

    my_print("\n=== Симуляция завершена ===\n");
    my_print("Режим: TCP-сервер и независимые клиенты\n");
    my_print("Причина: %s\n", end_reason_text(w->end_reason));
    print_stats(w);
    write_log(w, "TCP-сервер и независимые клиенты");
    return network_ok || !keep_running ? 0 : 1;
}
