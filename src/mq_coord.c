// mq_coord.c - вариант 4: координатор на очередях сообщений POSIX. Разделяемой памяти нет: состоянием мира владеет
// только координатор, участники получают снимок обстановки сообщением и возвращают решение. Семафоры по-прежнему
// размечают фазы такта. Запуск: ./tankfire_mq_coord --tanks 3 --guns 1, затем ./tankfire_mq_worker tank|gun
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <mqueue.h>
#include "sim.h"

// Проверка хода танка: координатор не доверяет отчёту участника
static int move_ok(const World *w, const Tank *old_t, const Tank *new_t) {
    int dx = new_t->x - old_t->x, dy = new_t->y - old_t->y;
    if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx && dy)) {
        return 0; // Не более одной клетки и только по вертикали/горизонтали
    }
    if (new_t->x < 0 || new_t->x >= w->cfg.field_w || new_t->y < 0 || new_t->y >= w->cfg.field_h) {
        return 0; // Инвариант: не выходит за границы
    }

    if (w->field[new_t->y][new_t->x] != CELL_EMPTY) {
        return 0; // И не сквозь препятствие
    }
    for (int i = 0; i < w->n_tanks; i++) {
        const Tank *o = &w->tanks[i];
        if (o->id != old_t->id && o->alive && o->x == new_t->x && o->y == new_t->y) {
            return 0; // Клетка уже занята другим танком
        }
    }
    return 1;
}

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);
    int rc = config_parse_args(&cfg, argc, argv);
    if (rc != 0) {
        return rc > 0 ? 0 : 1;
    }

    install_signal_handlers();

    static World world; // Мир живёт в обычной памяти координатора
    World *w = &world;
    world_init(w, &cfg);

    struct mq_attr attr = {0};
    attr.mq_maxmsg = 10; // Системный предел по умолчанию
    attr.mq_msgsize = sizeof(Msg);
    mq_unlink(MQ_COORD_NAME); // Снять остатки прошлого запуска
    mqd_t mq_in = mq_open(MQ_COORD_NAME, O_CREAT | O_RDONLY, 0600, &attr);
    if (mq_in == (mqd_t) -1) {
        my_print("mq_open: %s\n", strerror(errno));
        return 1;
    }

    SyncSet sync;
    if (sync_open(&sync, w->n_workers, 1) != 0) {
        mq_close(mq_in);
        mq_unlink(MQ_COORD_NAME);
        return 1;
    }

    my_print("=== Координатор поля (очереди сообщений POSIX) ===\n");
    config_print(&cfg);
    my_print("\nРазмер сообщения %zu байт. Запустите ./tankfire_mq_worker tank|gun\n", sizeof(Msg));

    // Регистрация: участник шлёт свой pid, в ответ получает роль и слот
    mqd_t mq_out[MAX_WORKERS];
    static Msg m; // Структура большая, на стек не кладём
    while (keep_running && w->registered < w->n_workers) {
        if (mq_receive(mq_in, (char *) &m, sizeof(m), NULL) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (m.type != MT_REGISTER) {
            continue;
        }
        int idx, slot;
        if (m.role == ROLE_TANK) {
            if (w->reg_tanks >= w->n_tanks) {
                continue;
            }
            idx = w->reg_tanks++;
            slot = idx;
        } else {
            if (w->reg_guns >= w->n_guns) {
                continue;
            }
            idx = w->reg_guns++;
            slot = w->n_tanks + idx;
        }
        w->registered++;

        char qname[64];
        snprintf(qname, sizeof(qname), MQ_WORKER_FMT, (int) m.pid);
        mq_out[slot] = mq_open(qname, O_WRONLY);
        if (mq_out[slot] == (mqd_t) -1) {
            my_print("Очередь участника pid %ld недоступна\n", m.pid);
            continue;
        }
        Msg wel = {0};
        wel.type = MT_WELCOME;
        wel.role = m.role;
        wel.idx = idx;
        wel.slot = slot;
        wel.cfg = w->cfg;
        mq_send(mq_out[slot], (char *) &wel, sizeof(wel), 0);
        my_print("Зарегистрирован %s %d (pid %ld), слот %d -- всего %d из %d\n",
                 m.role == ROLE_TANK ? "танк" : "орудие", idx + 1, m.pid, slot, w->registered, w->n_workers);
    }

    if (keep_running) {
        my_print("Все на местах, начинаем\n");
        sleep_ms(500);
    }

    while (keep_running) {
        w->n_events = 0;

        // Фаза 1: рассылаем снимок обстановки и открываем стартовые семафоры
        memset(&m, 0, sizeof(m));
        m.type = MT_TICK;
        m.tick = w->tick;
        m.cfg = w->cfg;
        m.n_tanks = w->n_tanks;
        m.n_guns = w->n_guns;
        memcpy(m.field, w->field, sizeof(m.field));
        memcpy(m.tanks, w->tanks, sizeof(m.tanks));
        memcpy(m.guns, w->guns, sizeof(m.guns));
        for (int s = 0; s < w->n_workers; s++) {
            m.slot = s;
            m.rng = w->rng_state[s];
            mq_send(mq_out[s], (char *) &m, sizeof(m), 0);
            sem_post(sync.start[s]);
        }

        // Фаза 2: ждём, пока все отчитаются
        int ok = 1;
        for (int i = 0; i < w->n_workers; i++) {
            if (sem_wait_safe(sync.done) != 0) {
                ok = 0;
                break;
            }
        }
        if (!ok) {
            break;
        }

        // Фаза 3: разбираем отчёты и применяем их сами
        for (int i = 0; i < w->n_workers; i++) {
            if (mq_receive(mq_in, (char *) &m, sizeof(m), NULL) < 0 || m.type != MT_REPORT) {
                continue;
            }
            if (m.role == ROLE_TANK) {
                Tank *t = &w->tanks[m.idx];
                if (t->alive && move_ok(w, t, &m.tanks[m.idx])) {
                    *t = m.tanks[m.idx];
                } else if (t->alive) {
                    add_event(w, "Координатор: ход танка %d отклонён", t->id);
                }
            } else {
                Gun *g = &w->guns[m.idx];
                *g = m.guns[m.idx];
                if (m.fired) {
                    for (int k = 0; k < MAX_SHELLS; k++) {
                        if (!w->shells[k].active) {
                            w->shells[k] = m.shell;
                            break;
                        }
                    }
                }
            }
            w->stats.tank_moves += m.delta.tank_moves;
            w->stats.observations += m.delta.observations;
            w->stats.shots_fired += m.delta.shots_fired;
            w->rng_state[m.slot] = m.rng;
            for (int e = 0; e < m.n_events; e++) {
                add_event(w, "%s", m.events[e]);
            }
        }

        // Фаза 4: разрывы и кадр, пока участники стоят
        update_shells(w);
        w->tick++;
        draw_field(w);
        if (check_natural_end(w)) {
            break;
        }
        sleep_ms(w->cfg.tick_delay_ms);
    }

    if (w->end_reason == END_NONE) {
        w->end_reason = END_INTERRUPTED;
    }
    Msg stop = {0};
    stop.type = MT_STOP;
    for (int s = 0; s < w->registered; s++) {
        mq_send(mq_out[s], (char *) &stop, sizeof(stop), 0);
        sem_post(sync.start[s]);
        mq_close(mq_out[s]);
    }

    // Докручиваем летящие снаряды, иначе статистика не сойдётся
    int guard = 0;
    while (shells_in_flight(w) && guard++ < 1000) {
        w->n_events = 0;
        w->tick++;
        update_shells(w);
    }

    my_print("\n=== Симуляция завершена ===\n");
    my_print("Режим: независимые процессы + именованные семафоры + очереди сообщений\n");
    my_print("Причина: %s\n", end_reason_text(w->end_reason));
    print_stats(w);
    write_log(w, "независимые процессы + именованные семафоры + очереди сообщений");

    sleep_ms(300);
    sync_close(&sync);
    sync_unlink(w->n_workers);
    mq_close(mq_in);
    mq_unlink(MQ_COORD_NAME);
    my_print("Очередь и семафоры удалены\n");
    return 0;
}
