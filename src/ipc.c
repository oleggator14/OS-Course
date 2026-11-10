// ipc.c - взаимодействие процессов: разделяемая память, семафоры,
// протокол такта, завершение по сигналу. Заменяет pthread-мьютекс,
// условную переменную и семафор этапа 2
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include "sim.h"

volatile sig_atomic_t keep_running = 1;

static void signal_handler(int sig) {
    (void) sig;
    keep_running = 0; // Вся уборка в main, здесь только флаг
}

// sigaction, а не signal()
void install_signal_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

// Задержка отображения, параметр --delay
void sleep_ms(int ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long) (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

// Одна точка вывода диагностики
static void *ipc_fail(const char *what) {
    my_print("%s: %s\n", what, strerror(errno));
    return NULL;
}

// Отобразить сегмент в своё адресное пространство.
// create = 1 координатор, 0 подключение к готовому.
// Дескриптор закрывается сразу: отображение живёт независимо от него
World *shm_map(const char *name, int create) {
    int fd = shm_open(name, create ? (O_CREAT | O_RDWR) : O_RDWR, 0600);
    if (fd < 0) {
        return ipc_fail(create ? "shm_open" : "shm_open (координатор запущен?)");
    }
    // Свежий объект нулевого размера: без ftruncate первое обращение
    // к отображённой памяти убило бы процесс по SIGBUS
    if (create && ftruncate(fd, sizeof(World)) < 0) {
        close(fd);
        return ipc_fail("ftruncate");
    }
    // MAP_SHARED делает страницы общими между процессами
    void *p = mmap(NULL, sizeof(World), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        return ipc_fail("mmap");
    }
    return (World *) p;
}

void shm_unmap(World *w) {
    if (w) {
        munmap(w, sizeof(World));
    }
}

// Память освободится, когда отключится последний процесс
void shm_remove(const char *name) { shm_unlink(name); }

// Начальные значения задают роль: мьютекс свободен (1),
// счётчик отчётов и разрешения на такт пусты (0)
int sync_open(SyncSet *s, int n_workers, int create) {
    memset(s, 0, sizeof(*s));
    s->n_start = n_workers;
    s->named = 1;

    if (create) {
        sync_unlink(n_workers); // Снять остатки прошлого аварийного запуска
    }
    int flags = create ? O_CREAT : 0;

    s->mutex = sem_open(SEM_MUTEX_NAME, flags, 0600, 1);
    s->done = sem_open(SEM_DONE_NAME, flags, 0600, 0);
    if (s->mutex == SEM_FAILED || s->done == SEM_FAILED) {
        ipc_fail("sem_open");
        return -1;
    }

    // По отдельному семафору на участника
    for (int i = 0; i < n_workers; i++) {
        char name[64];
        snprintf(name, sizeof(name), SEM_START_FMT, i);
        s->start[i] = sem_open(name, flags, 0600, 0);
        if (s->start[i] == SEM_FAILED) {
            ipc_fail("sem_open(start)");
            return -1;
        }
    }
    return 0;
}

// Вариант 2: семафоры лежат внутри разделяемой памяти и не имеют имён
// в системе. pshared = 1 - разрешить использование разными процессами.
// Доступны только тем, кто отобразил этот сегмент
void sync_init_unnamed(SyncSet *s, World *w, int n_workers) {
    memset(s, 0, sizeof(*s));
    s->n_start = n_workers;
    sem_init(&w->sem_mutex_storage, 1, 1);
    sem_init(&w->sem_done_storage, 1, 0);
    for (int i = 0; i < n_workers; i++) {
        sem_init(&w->sem_start_storage[i], 1, 0);
        s->start[i] = &w->sem_start_storage[i];
    }
    s->mutex = &w->sem_mutex_storage;
    s->done = &w->sem_done_storage;
}

void sync_destroy_unnamed(SyncSet *s, World *w) {
    sem_destroy(&w->sem_mutex_storage);
    sem_destroy(&w->sem_done_storage);
    for (int i = 0; i < s->n_start; i++) {
        sem_destroy(&w->sem_start_storage[i]);
    }
}

// Закрыть свои дескрипторы: имена остаются в системе
void sync_close(SyncSet *s) {
    if (!s->named) {
        return; // Неименованным семафорам закрывать нечего
    }
    if (s->mutex && s->mutex != SEM_FAILED) {
        sem_close(s->mutex);
    }
    if (s->done && s->done != SEM_FAILED) {
        sem_close(s->done);
    }
    for (int i = 0; i < s->n_start; i++) {
        if (s->start[i] && s->start[i] != SEM_FAILED) {
            sem_close(s->start[i]);
        }
    }
}

// Удалить имена семафоров. Делает только координатор
void sync_unlink(int n_workers) {
    sem_unlink(SEM_MUTEX_NAME);
    sem_unlink(SEM_DONE_NAME);
    for (int i = 0; i < n_workers; i++) {
        char name[64];
        snprintf(name, sizeof(name), SEM_START_FMT, i);
        sem_unlink(name);
    }
}

// Возвращает -1, когда пора завершаться
int sem_wait_safe(sem_t *s) {
    while (sem_wait(s) == -1) {
        if (errno == EINTR && keep_running) {
            continue;
        }
        return -1;
    }
    return 0;
}

// Тело участника: ждать свой такт, сделать одно действие, отчитаться.
void worker_loop(World *w, SyncSet *s, Role role, int entity_idx, int slot) {
    while (1) {
        // У семафора, есть память - если координатор сделал post раньше, разрешение не потеряется
        if (sem_wait_safe(s->start[slot]) != 0) {
            break;
        }
        if (!w->running || !keep_running) {
            break; // Координатор объявил завершение
        }

        if (sem_wait_safe(s->mutex) != 0) {
            break;
        }
        if (role == ROLE_TANK) {
            tank_step(w, entity_idx, slot);
        } else {
            gun_step(w, entity_idx, slot);
        }
        sem_post(s->mutex);

        sem_post(s->done); // Отчёт координатору
    }
}

// Главный цикл координатора. Такт из четырёх фаз: объявление, действия участников, сбор отчётов, разрывы и кадр.
// Разрывы считаются, когда все участники стоят: это даёт инвариант "попадание определяется по состоянию поля в момент
// разрыва"
void coordinator_run(World *w, SyncSet *s, const char *mode) {
    while (keep_running) {
        sem_wait_safe(s->mutex);
        w->n_events = 0;
        w->tick_id++;
        sem_post(s->mutex);

        int ok = 1;
        if (w->cfg.strict) {
            // Участники ходят по очереди: следующий получает разрешение только после отчёта предыдущего
            // Нужен для воспроизводимых прогонов, когда результат не должен зависеть от планировщика
            for (int i = 0; i < w->n_workers; i++) {
                sem_post(s->start[i]);
                if (sem_wait_safe(s->done) != 0) {
                    ok = 0;
                    break;
                }
            }
        } else {
            // Все действуют одновременно, порядок выбирает планировщик ОС
            for (int i = 0; i < w->n_workers; i++) {
                sem_post(s->start[i]);
            }
            for (int i = 0; i < w->n_workers; i++) {
                if (sem_wait_safe(s->done) != 0) {
                    ok = 0; // Прервано сигналом
                    break;
                }
            }
        }
        if (!ok) {
            break;
        }

        sem_wait_safe(s->mutex);
        update_shells(w);
        w->tick++;
        draw_field(w);
        int finished = check_natural_end(w);
        sem_post(s->mutex);

        if (finished) {
            break;
        }
        sleep_ms(w->cfg.tick_delay_ms); // Задержка вне мьютекса
    }

    if (w->end_reason == END_NONE) {
        w->end_reason = END_INTERRUPTED;
    }
    // Будим участников, чтобы они вышли из ожидания такта
    w->running = 0;
    for (int i = 0; i < w->n_workers; i++) {
        sem_post(s->start[i]);
    }

    // Докручиваем летящие снаряды, иначе статистика не сойдётся
    int guard = 0;
    while (shells_in_flight(w) && guard++ < 1000) {
        w->n_events = 0;
        w->tick++;
        update_shells(w);
    }

    my_print("\n=== Симуляция завершена ===\n");
    my_print("Режим: %s\n", mode);
    my_print("Причина: %s\n", end_reason_text(w->end_reason));
    print_stats(w);
    write_log(w, mode);
}
