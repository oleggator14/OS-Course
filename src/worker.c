// worker.c - вариант 3: процесс-участник как самостоятельная программа. Подключается к разделяемой памяти и семафорам
// по имени, занимает свободное место своей роли и работает по общему протоколу такта.
// Запуск: ./tankfire_worker tank | ./tankfire_worker gun
#include <string.h>
#include <unistd.h>
#include "sim.h"

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "tank") && strcmp(argv[1], "gun"))) {
        my_print("Использование: %s tank|gun\n", argv[0]);
        return 1;
    }
    Role role = !strcmp(argv[1], "tank") ? ROLE_TANK : ROLE_GUN;

    install_signal_handlers();

    World *w = shm_map(SHM_NAME, 0);
    if (!w) {
        my_print("Сначала запустите ./tankfire_coord\n");
        return 1;
    }

    SyncSet sync;
    if (sync_open(&sync, w->n_workers, 0) != 0) {
        shm_unmap(w);
        return 1;
    }

    // Место занимается под мьютексом, иначе два процесса получили бы один слот
    if (sem_wait_safe(sync.mutex) != 0) {
        return 1;
    }
    int idx = (role == ROLE_TANK) ? w->reg_tanks : w->reg_guns;
    int limit = (role == ROLE_TANK) ? w->n_tanks : w->n_guns;
    if (idx >= limit) {
        sem_post(sync.mutex);
        my_print("Все %d мест этой роли заняты\n", limit);
        sync_close(&sync);
        shm_unmap(w);
        return 1;
    }
    int slot; // Слоты [0, n_tanks) -- танки, дальше орудия
    if (role == ROLE_TANK) {
        w->reg_tanks++;
        slot = idx;
        my_print("Танк %d (pid %d) занял (%d,%d), слот %d\n", w->tanks[idx].id, (int) getpid(), w->tanks[idx].x,
                 w->tanks[idx].y, slot);
    } else {
        w->reg_guns++;
        slot = w->n_tanks + idx;
        my_print("Орудие %d (pid %d) развёрнуто в (%d,%d), слот %d\n", w->guns[idx].id, (int) getpid(), w->guns[idx].x,
                 w->guns[idx].y, slot);
    }
    w->registered++;
    sem_post(sync.mutex);

    worker_loop(w, &sync, role, idx, slot);

    if (role == ROLE_TANK) {
        my_print("Танк %d завершает работу: %s, ходов %d\n", w->tanks[idx].id,
                 w->tanks[idx].alive ? "уцелел" : "уничтожен", w->tanks[idx].moves);
    } else {
        my_print("Орудие %d завершает работу: снарядов осталось %d\n", w->guns[idx].id, w->guns[idx].ammo);
    }

    sync_close(&sync);
    shm_unmap(w);
    return 0;
}
