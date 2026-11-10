// main.c - вариант 1: родительский процесс порождает дочерние по числу сущностей.
// Взаимодействие: именованные POSIX-семафоры + разделяемая память POSIX.
// На этапе 2 те же сущности были потоками одного процесса
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include "sim.h"

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);
    int rc = config_parse_args(&cfg, argc, argv);
    if (rc != 0) {
        return rc > 0 ? 0 : 1; // --help => 0, ошибка разбора => 1
    }

    install_signal_handlers();

    // Мир переезжает из глобальной переменной в разделяемую память
    World *w = shm_map(SHM_NAME, 1);
    if (!w) {
        return 1;
    }
    world_init(w, &cfg);

    SyncSet sync;
    if (sync_open(&sync, w->n_workers, 1) != 0) {
        shm_unmap(w);
        shm_remove(SHM_NAME);
        return 1;
    }

    my_print("=== Огонь по движущимся танкам (процессы, именованные семафоры) ===\n");
    config_print(&cfg);
    my_print("Участников: %d. Ctrl+C -- корректное завершение\n\n", w->n_workers);
    sleep_ms(700);

    // По процессу на каждую сущность вместо pthread_create
    pid_t pids[MAX_WORKERS];
    int n_children = 0;
    for (int slot = 0; slot < w->n_workers; slot++) {
        pid_t pid = fork();
        if (pid < 0) {
            my_print("fork: не удалось создать процесс участника %d\n", slot);
            break;
        }
        if (pid == 0) {
            // Дочерний процесс: память и семафоры унаследованы через fork,
            // открывать заново не нужно. Слоты [0, n_tanks) -- танки
            Role role = (slot < w->n_tanks) ? ROLE_TANK : ROLE_GUN;
            int idx = (role == ROLE_TANK) ? slot : slot - w->n_tanks;
            worker_loop(w, &sync, role, idx, slot);
            sync_close(&sync);
            shm_unmap(w);
            _exit(0); // _exit, а не exit: не трогаем буферы родителя
        }
        pids[n_children++] = pid;
    }

    // Родитель играет роль координатора поля
    coordinator_run(w, &sync, "процессы + именованные семафоры + разделяемая память");

    // Аналог pthread_join: ждём фактического завершения детей
    for (int i = 0; i < n_children; i++) {
        waitpid(pids[i], NULL, 0);
    }
    my_print("Дочерних процессов завершено: %d\n", n_children);

    // Уборка обязательна при любом способе выхода: иначе объекты
    // останутся в /dev/shm после завершения программы
    sync_close(&sync);
    sync_unlink(w->n_workers);
    shm_unmap(w);
    shm_remove(SHM_NAME);
    my_print("Разделяемая память и семафоры удалены\n");
    return 0;
}
