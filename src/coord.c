// coord.c - вариант 3: координатор поля как самостоятельная программа. Участники не порождаются fork(), а запускаются
// независимо и находят общее состояние по имени сегмента и семафоров. Запуск: ./tankfire_coord --tanks 3 --guns 1,
// затем ./tankfire_worker tank|gun
#include "sim.h"

int main(int argc, char **argv) {
    Config cfg;
    config_defaults(&cfg);
    int rc = config_parse_args(&cfg, argc, argv);
    if (rc != 0) {
        return rc > 0 ? 0 : 1;
    }

    install_signal_handlers();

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

    my_print("=== Координатор поля (независимые процессы) ===\n");
    config_print(&cfg);
    my_print("\nЗапустите участников: ./tankfire_worker tank (%d раз), gun (%d раз)\n", w->n_tanks, w->n_guns);

    // Ждём, пока все подключатся: участники сами увеличивают registered
    int shown = -1;
    while (keep_running && w->registered < w->n_workers) {
        if (w->registered != shown) {
            shown = w->registered;
            my_print("Подключено %d из %d\n", shown, w->n_workers);
        }
        sleep_ms(200);
    }

    if (keep_running) {
        my_print("Все на местах, начинаем\n");
        sleep_ms(500);
        coordinator_run(w, &sync, "независимые процессы + именованные семафоры + разделяемая память");
    } else {
        // Ctrl+C во время ожидания: всё равно освобождаем участников
        w->running = 0;
        for (int i = 0; i < w->n_workers; i++) {
            sem_post(sync.start[i]);
        }
    }

    sleep_ms(300); // Даём участникам выйти из своих циклов
    sync_close(&sync);
    sync_unlink(w->n_workers);
    shm_unmap(w);
    shm_remove(SHM_NAME);
    my_print("Разделяемая память и семафоры удалены\n");
    return 0;
}
