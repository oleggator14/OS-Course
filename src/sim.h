#ifndef SIM_H
#define SIM_H

#include <signal.h>
#include <stdarg.h>
// Многопоточность
#include <semaphore.h>

// Размеры поля
#define FIELD_W 20
#define FIELD_H 10

// Максимальное количество сущностей
#define MAX_TANKS 5
#define MAX_GUNS 2
#define MAX_SHELLS 20
#define MAX_EVENTS 128
#define EVENT_LEN 192

// Максимальное число рабочих процессов (танки + орудия)
#define MAX_WORKERS (MAX_TANKS + MAX_GUNS)

// Имена объектов POSIX IPC (по стандарту начинаются с '/')
#define SHM_NAME "/tankfire_shm"
#define SEM_MUTEX_NAME "/tankfire_sem_mutex"
#define SEM_DONE_NAME "/tankfire_sem_done"
#define SEM_START_FMT "/tankfire_sem_start_%d"
#define MQ_COORD_NAME "/tankfire_mq_coord" // Очередь координатора (вариант 4)
#define MQ_WORKER_FMT "/tankfire_mq_worker_%d" // Очередь участника, по его pid

// Типы клеток
typedef enum {
    CELL_EMPTY = 0,
    CELL_OBSTACLE,
    CELL_WRECK // Подбитый танк (препятствие)
} CellType;

// Стратегия выбора точки прицеливания
typedef enum {
    AIM_LAST_SEEN = 0, // Бьём по последней известной клетке
    AIM_PREDICT // Экстраполируем ход цели на время полёта снаряда
} AimStrategy;

typedef enum { MOVE_STRAIGHT = 0, MOVE_RANDOM } MoveStrategy;

// Роль рабочего процесса
typedef enum { ROLE_TANK = 0, ROLE_GUN, ROLE_OBSERVER } Role;

// Структура танка
typedef struct {
    int id;
    int x, y;
    int hp;
    int hp_max;
    int alive;
    int dx, dy; // Направление движения
    int moves; // Сколько раз танк реально переместился
} Tank;

// Структура орудия
typedef struct {
    int id;
    int x, y;
    int ammo;
    int obs_range; // Дальность наблюдения
    int dmg_direct; // Урон прямого попадания
    int dmg_splash; // Урон близкого разрыва
    int flight_ticks; // Время полета снаряда
    int reload_ticks; // Перезарядка между выстрелами
    int spread; // Точность: разброс точки прицеливания в клетках
    int blast_radius; // Радиус поражения в клетках
    int aim; // AimStrategy: по последней позиции или с упреждением
    int target_id; // ID цели (-1 если нет)
    int last_seen_x; // Последнее известное положение цели
    int last_seen_y;
    int ready_tick; // Когда можно стрелять
} Gun;

// Структура снаряда
typedef struct {
    int active;
    int gun_id;
    int target_x, target_y; // Куда летит
    int impact_tick; // Когда взорвется
    int blast_radius; // Копируется из орудия при выстреле
    int aimed_at_id; // Только для протокола: в кого целились
    int dmg_direct; // Копируется из орудия при выстреле
    int dmg_splash; // Копируется из орудия при выстреле
} Shell;

// Конфигурация
typedef struct {
    int field_w, field_h; // Фактический размер внутри максимального массива
    int n_tanks; // Число танков (оно же число процессов-танков)
    int n_guns; // Число орудий
    int tank_x[MAX_TANKS], tank_y[MAX_TANKS]; // Заданные начальные позиции танков
    int n_tank_pos; // Сколько позиций задано явно, остальные по умолчанию
    int gun_x[MAX_GUNS], gun_y[MAX_GUNS];
    int n_gun_pos;
    int max_ticks; // 0 = без ограничения
    int tick_delay_ms; // Задержка между тактами
    int tank_hp;
    int gun_ammo;
    int num_obstacles; // Количество препятствий на поле
    int obs_range; // Дальность наблюдения
    int flight_ticks; // Задержка между наведением и разрывом
    int reload_ticks; // Перезарядка
    int spread; // Точность: разброс точки прицеливания
    int blast_radius; // Радиус поражения
    int dmg_direct; // Урон прямого попадания
    int dmg_splash; // Урон близкого разрыва
    int aim; // AimStrategy
    int move; // MoveStrategy
    int strict; // 1 = строгий порядок хода (воспроизводимый прогон)
    unsigned seed; // Зерно ГСЧ, 0 = взять время
    int quiet; // 1 = не перерисовывать кадр
    char log_path[128]; // Файл журнала
} Config;

// Причина завершения моделирования
typedef enum {
    END_NONE = 0,
    END_ALL_DESTROYED,
    END_NO_AMMO,
    END_TICK_LIMIT,
    END_INTERRUPTED,
    END_CONNECTION_LOST
} EndReason;

// Статистика
typedef struct {
    int shots_fired;
    int direct_hits;
    int near_hits;
    int misses;
    int tanks_destroyed;
    int tank_moves;
    int observations;
} Stats;

// Мир (все состояние игры)
typedef struct {
    Config cfg;
    int tick;
    CellType field[FIELD_H][FIELD_W];
    Tank tanks[MAX_TANKS];
    int n_tanks;
    Gun guns[MAX_GUNS];
    int n_guns;
    Shell shells[MAX_SHELLS];
    Stats stats;
    char events[MAX_EVENTS][EVENT_LEN]; // Массив строк для событий такта
    int n_events; // Счетчик событий
    int tick_id; // Номер такта, который потокам надо отработать
    int running; // 0 => всем участникам пора завершаться
    int end_reason; // EndReason: почему моделирование закончилось
    int n_workers; // Сколько участников ждёт координатор
    int registered; // Сколько участников уже подключилось
    int reg_tanks; // Сколько процессов-танков заняло места
    int reg_guns; // Сколько процессов-орудий заняло места
    unsigned rng_state[MAX_WORKERS + 1]; // Свой поток случайных чисел на участника, последний индекс -- координатору
    // Неименованные семафоры варианта 2: лежат ВНУТРИ разделяемой памяти,
    // инициализируются sem_init(..., pshared=1, ...). В варианте 1 не используются
    sem_t sem_mutex_storage;
    sem_t sem_done_storage;
    sem_t sem_start_storage[MAX_WORKERS];
} World;

// Сообщение варианта 4. Одна структура в обе стороны: тогда у обеих
// очередей одинаковый размер сообщения и код короче. Указателей внутри
// нет -- очередь копирует байты между адресными пространствами
typedef enum {
    MT_REGISTER = 1, // участник -> координатор: прошу место
    MT_WELCOME, // координатор -> участник: роль, индекс, слот
    MT_TICK, // координатор -> участник: снимок обстановки
    MT_STOP, // координатор -> участник: завершение
    MT_REPORT // участник -> координатор: результат действия
} MsgType;

typedef struct {
    int type;
    int role, idx, slot, tick;
    long pid;
    Config cfg;
    CellType field[FIELD_H][FIELD_W];
    Tank tanks[MAX_TANKS];
    Gun guns[MAX_GUNS];
    int n_tanks, n_guns;
    unsigned rng; // Состояние ГСЧ участника на этот такт
    int fired; // 1 => орудие сформировало выстрел
    Shell shell;
    Stats delta; // Прирост статистики за такт
    int n_events;
    char events[4][EVENT_LEN];
} Msg;

typedef struct {
    Config cfg;
    int tick, end_reason;
    CellType field[FIELD_H][FIELD_W];
    Tank tanks[MAX_TANKS];
    Gun guns[MAX_GUNS];
    Shell shells[MAX_SHELLS];
    int n_tanks, n_guns;
    Stats stats;
    int n_events;
    char events[MAX_EVENTS][EVENT_LEN];
} Frame;

// Набор синхропримитивов. У каждого процесса свой экземпляр.
typedef struct {
    sem_t *mutex; // Взаимное исключение при доступе к World
    sem_t *done; // Считающий: участник отчитался о такте
    sem_t *start[MAX_WORKERS]; // По одному на участника - чей такт
    int n_start;
    int named; // 1 = именованные (нужен sem_close), 0 = в разделяемой памяти
} SyncSet;

// Прототипы функций
void world_init(World *w, const Config *cfg);
void generate_obstacles(World *w);
void update_shells(World *w);
void draw_field(const World *w);
void print_stats(const World *w);
void my_print(const char *fmt, ...);
int shells_in_flight(const World *w);
void add_event(World *w, const char *fmt, ...);
int check_natural_end(World *w); // Выставляет end_reason, возвращает 1 если пора выходить
const char *end_reason_text(int reason);
void write_log(const World *w, const char *mode);

// Одно действие одной сущности за такт (вызывается под захваченным мьютексом)
void tank_step(World *w, int idx, int slot);
void gun_step(World *w, int idx, int slot);

// Общий сетевой протокол расчёта такта
void network_make_tick(const World *w, int slot, Msg *m);
int network_report_valid(const World *w, const Msg *m, int slot);
void network_apply_report(World *w, const Msg *m);
void network_make_report(const Msg *tick, Role role, int idx, int slot, Msg *report);
void network_make_frame(const World *w, Frame *frame);
int network_show_frame(const Frame *frame);

// Разделяемая память и семафоры
World *shm_map(const char *name, int create); // create: 1 создать, 0 подключиться
void shm_unmap(World *w);
void shm_remove(const char *name); // Удалить имя сегмента из системы
int sync_open(SyncSet *s, int n_workers, int create); // Именованные, 0 ok, -1 ошибка
void sync_init_unnamed(SyncSet *s, World *w, int n_workers); // Неименованные в shm
void sync_destroy_unnamed(SyncSet *s, World *w);
void sync_close(SyncSet *s); // Закрыть свои дескрипторы
void sync_unlink(int n_workers); // Удалить имена семафоров, делает координатор

// Разбор параметров запуска (cli.c)
void config_defaults(Config *c);
int config_parse_args(Config *c, int argc, char **argv); // 0 ok, 1 выход, -1 ошибка
int config_load_file(Config *c, const char *path);
void config_print(const Config *c);
void print_usage(const char *prog);

// Генератор случайных чисел (своё состояние у каждого участника)
unsigned rng_next(unsigned *state);
int rng_range(unsigned *state, int n); // Число из диапазона [0, n)

// Протокол такта и завершение по сигналу (ipc.c)
int sem_wait_safe(sem_t *s); // Ожидание семафора, устойчивое к EINTR
void worker_loop(World *w, SyncSet *s, Role role, int entity_idx, int slot);
void coordinator_run(World *w, SyncSet *s, const char *mode); // Главный цикл тактов
void sleep_ms(int ms);
void install_signal_handlers(void);

extern volatile sig_atomic_t keep_running;
#endif
