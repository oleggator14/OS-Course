// main_unnamed.c -- вариант 2: тот же сценарий, но синхронизация на неименованных POSIX-семафорах, размещённых в
// разделяемой памяти. Отличие от варианта 1 одно: семафоры не имеют имён в системе, они лежат полями структуры
// World и инициализируются sem_init с pshared = 1. Доступ к ним получают только процессы, отобразившие этот сегмент -
// здесь дети, унаследовавшие отображение через fork. Логика такта общая и лежит в ipc.c
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include "sim.h"

// Своё имя сегмента: вариант можно запускать параллельно с первым
#define SHM_NAME_UNNAMED "/tankfire_shm_unnamed"

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);
    int rc = config_parse_args(&cfg, argc, argv);
    if (rc != 0) {
        return rc > 0 ? 0 : 1;
    }

    install_signal_handlers();

    World *w = shm_map(SHM_NAME_UNNAMED, 1);
    if (!w) {
        return 1;
    }
    world_init(w, &cfg);

    // Семафоры создаются прямо внутри этого сегмента
    SyncSet sync;
    sync_init_unnamed(&sync, w, w->n_workers);

    my_print("=== Огонь по движущимся танкам (процессы, неименованные семафоры) ===\n");
    config_print(&cfg);
    my_print("Семафоры в разделяемой памяти (pshared=1), имён в системе не имеют\n");
    my_print("Участников: %d. Ctrl+C -- корректное завершение\n\n", w->n_workers);
    sleep_ms(700);

    pid_t pids[MAX_WORKERS];
    int n_children = 0;
    for (int slot = 0; slot < w->n_workers; slot++) {
        pid_t pid = fork();
        if (pid < 0) {
            my_print("fork: не удалось создать процесс участника %d\n", slot);
            break;
        }
        if (pid == 0) {
            Role role = (slot < w->n_tanks) ? ROLE_TANK : ROLE_GUN;
            int idx = (role == ROLE_TANK) ? slot : slot - w->n_tanks;
            worker_loop(w, &sync, role, idx, slot);
            shm_unmap(w);
            _exit(0);
        }
        pids[n_children++] = pid;
    }

    coordinator_run(w, &sync, "процессы + неименованные семафоры в разделяемой памяти");

    for (int i = 0; i < n_children; i++) {
        waitpid(pids[i], NULL, 0);
    }
    my_print("Дочерних процессов завершено: %d\n", n_children);

    // Семафоры уничтожаются до освобождения сегмента: они внутри него
    sync_destroy_unnamed(&sync, w);
    shm_unmap(w);
    shm_remove(SHM_NAME_UNNAMED);
    my_print("Разделяемая память освобождена, семафоры уничтожены\n");
    return 0;
}
