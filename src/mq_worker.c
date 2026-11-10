// mq_worker.c - вариант 4: участник на очередях сообщений. Доступа к состоянию мира нет: получает снимок обстановки
// сообщением, принимает решение теми же tank_step/gun_step на локальной копии и возвращает координатору только своё
// решение. Запуск: ./tankfire_mq_worker tank | ./tankfire_mq_worker gun
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <mqueue.h>
#include "sim.h"

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "tank") && strcmp(argv[1], "gun"))) {
        my_print("Использование: %s tank|gun\n", argv[0]);
        return 1;
    }
    Role role = !strcmp(argv[1], "tank") ? ROLE_TANK : ROLE_GUN;
    long pid = (long) getpid();

    install_signal_handlers();

    // Своя очередь: по ней координатор шлёт снимки обстановки
    char qname[64];
    snprintf(qname, sizeof(qname), MQ_WORKER_FMT, (int) pid);
    struct mq_attr attr = {0};
    attr.mq_maxmsg = 4;
    attr.mq_msgsize = sizeof(Msg);
    mq_unlink(qname);
    mqd_t mq_in = mq_open(qname, O_CREAT | O_RDONLY, 0600, &attr);
    mqd_t mq_out = mq_open(MQ_COORD_NAME, O_WRONLY);
    if (mq_in == (mqd_t) -1 || mq_out == (mqd_t) -1) {
        my_print("Очередь недоступна: %s (запущен ли ./tankfire_mq_coord?)\n", strerror(errno));
        return 1;
    }

    static Msg m;
    m.type = MT_REGISTER;
    m.role = role;
    m.pid = pid;
    mq_send(mq_out, (char *) &m, sizeof(m), 0);

    // Ответ ждём с таймаутом: если мест нет, координатор не ответит,
    // и бесконечное ожидание оставило бы зависший процесс с очередью
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    if (mq_timedreceive(mq_in, (char *) &m, sizeof(m), NULL, &deadline) < 0 || m.type != MT_WELCOME) {
        my_print("Регистрация не подтверждена за 5 с: вероятно, все места заняты\n");
        mq_close(mq_in);
        mq_unlink(qname);
        return 1;
    }
    int idx = m.idx, slot = m.slot;
    int n_workers = m.cfg.n_tanks + m.cfg.n_guns;
    my_print("%s %d (pid %ld) зарегистрирован, слот %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1, pid, slot);

    SyncSet sync;
    if (sync_open(&sync, n_workers, 0) != 0) {
        return 1;
    }

    static World local; // Локальная копия только для принятия решения
    int ticks = 0;
    while (1) {
        if (sem_wait_safe(sync.start[slot]) != 0) {
            break;
        }
        if (mq_receive(mq_in, (char *) &m, sizeof(m), NULL) < 0) {
            if (errno == EINTR && keep_running) {
                continue;
            }
            break;
        }
        if (m.type == MT_STOP || !keep_running) {
            break;
        }

        // Восстанавливаем обстановку в локальной копии мира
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

        // Отчёт: своё новое состояние, выстрел и события
        m.type = MT_REPORT;
        m.role = role;
        m.idx = idx;
        m.slot = slot;
        m.rng = local.rng_state[slot];
        m.delta = local.stats;
        m.fired = 0;
        memcpy(m.tanks, local.tanks, sizeof(m.tanks));
        memcpy(m.guns, local.guns, sizeof(m.guns));
        for (int k = 0; k < MAX_SHELLS; k++) {
            if (local.shells[k].active) {
                m.fired = 1;
                m.shell = local.shells[k];
                break;
            }
        }
        m.n_events = local.n_events < 4 ? local.n_events : 4;
        for (int e = 0; e < m.n_events; e++) {
            snprintf(m.events[e], EVENT_LEN, "%s", local.events[e]);
        }
        mq_send(mq_out, (char *) &m, sizeof(m), 0);
        ticks++;

        sem_post(sync.done);
    }

    my_print("%s %d завершает работу, тактов отработано %d\n", role == ROLE_TANK ? "Танк" : "Орудие", idx + 1, ticks);
    sync_close(&sync);
    mq_close(mq_in);
    mq_close(mq_out);
    mq_unlink(qname); // Свою очередь участник убирает сам
    return 0;
}
