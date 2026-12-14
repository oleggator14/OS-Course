#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include "sim.h"

// Простая функция вывода через write()
void my_print(const char *fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (len > 0) {
        if ((size_t) len >= sizeof(buf)) {
            len = sizeof(buf) - 1; // Защита от выхода за границы буфера
        }
        write(STDOUT_FILENO, buf, len);
    }
}

// Генерация препятствий
void generate_obstacles(World *w) {
    int placed = 0, guard = 0;
    unsigned *rng = &w->rng_state[MAX_WORKERS]; // генератор координатора
    while (placed < w->cfg.num_obstacles && guard < 1000) {
        int x = rng_range(rng, w->cfg.field_w);
        int y = rng_range(rng, w->cfg.field_h);
        guard++;
        // Нельзя занимать стартовые клетки танков и орудий
        int busy = 0;
        for (int i = 0; i < w->n_tanks; i++) {
            if (w->tanks[i].x == x && w->tanks[i].y == y) {
                busy = 1;
            }
        }
        for (int i = 0; i < w->n_guns; i++) {
            if (w->guns[i].x == x && w->guns[i].y == y) {
                busy = 1;
            }
        }
        if (busy) {
            continue;
        }
        if (w->field[y][x] == CELL_EMPTY) {
            w->field[y][x] = CELL_OBSTACLE;
            placed++;
        }
    }
}

// Инициализация мира
void world_init(World *w, const Config *cfg) {
    memset(w, 0, sizeof(*w));
    w->cfg = *cfg;
    w->tick = 0;
    w->tick_id = 0;
    w->running = 1;
    w->n_tanks = cfg->n_tanks;
    w->n_guns = cfg->n_guns;
    w->n_workers = cfg->n_tanks + cfg->n_guns;
    w->registered = 0;

    // Каждому участнику свой поток случайных чисел от общего зерна
    for (int i = 0; i <= MAX_WORKERS; i++) {
        w->rng_state[i] = cfg->seed + (unsigned) (i * 7919);
    }

    // Создаем танки: позиция из конфига, если задана, иначе верхняя полоса
    for (int i = 0; i < w->n_tanks; i++) {
        w->tanks[i].id = i + 1;
        if (i < cfg->n_tank_pos) {
            w->tanks[i].x = cfg->tank_x[i];
            w->tanks[i].y = cfg->tank_y[i];
        } else {
            if (cfg->field_w == FIELD_W && cfg->field_h == FIELD_H) {
                w->tanks[i].x = (3 + i * 5) % FIELD_W;
                w->tanks[i].y = 1 + (i % 3);
            } else {
                w->tanks[i].x = 1 + i % (cfg->field_w - 2);
                w->tanks[i].y = 1 + i / (cfg->field_w - 2);
            }
        }
        w->tanks[i].hp = cfg->tank_hp;
        w->tanks[i].hp_max = cfg->tank_hp;
        w->tanks[i].alive = 1;
        w->tanks[i].dx = 1;
        w->tanks[i].dy = 0;
    }

    // Создаем орудия: позиция из конфига, если задана, иначе нижние углы
    for (int i = 0; i < w->n_guns; i++) {
        Gun *g = &w->guns[i];
        g->id = i + 1;
        if (i < cfg->n_gun_pos) {
            g->x = cfg->gun_x[i];
            g->y = cfg->gun_y[i];
        } else {
            g->x = (i == 0) ? 1 : cfg->field_w - 2;
            g->y = cfg->field_h - 2;
        }
        g->ammo = cfg->gun_ammo;
        g->obs_range = cfg->obs_range;
        g->dmg_direct = cfg->dmg_direct;
        g->dmg_splash = cfg->dmg_splash;
        g->flight_ticks = cfg->flight_ticks;
        g->reload_ticks = cfg->reload_ticks;
        g->spread = cfg->spread;
        g->blast_radius = cfg->blast_radius;
        g->aim = cfg->aim;
        g->target_id = -1;
        g->ready_tick = 0;
        g->last_seen_x = -1;
        g->last_seen_y = -1;
    }

    // Расставляем препятствия последними, чтобы не накрыть сущности
    generate_obstacles(w);
}

void add_event(World *w, const char *fmt, ...) {
    if (w->n_events >= MAX_EVENTS) {
        return; // лента переполнена - молча пропускаем
    }
    va_list args;
    va_start(args, fmt);
    vsnprintf(w->events[w->n_events], EVENT_LEN, fmt, args);
    va_end(args);
    w->n_events++;
}

// Линейный генератор вместо rand() потому, что rand() хранит состояние в libc
unsigned rng_next(unsigned *state) {
    *state = (*state) * 1103515245u + 12345u;
    return (*state >> 16) & 0x7FFFu; // Младшие биты у LCG плохие, берём старшие
}

int rng_range(unsigned *state, int n) {
    if (n <= 0) {
        return 0;
    }
    return (int) (rng_next(state) % (unsigned) n);
}

// Свободна ли клетка для танка: границы, препятствия, обломки,
// другие живые танки и орудия
static int cell_free(const World *w, int self, int x, int y) {
    if (x < 0 || x >= w->cfg.field_w || y < 0 || y >= w->cfg.field_h) {
        return 0;
    }
    if (w->field[y][x] != CELL_EMPTY) {
        return 0;
    }
    for (int i = 0; i < w->n_tanks; i++) {
        if (i != self && w->tanks[i].alive && w->tanks[i].x == x && w->tanks[i].y == y) {
            return 0; // Два танка не могут занимать одну клетку
        }
    }
    for (int i = 0; i < w->n_guns; i++) {
        if (w->guns[i].x == x && w->guns[i].y == y) {
            return 0;
        }
    }
    return 1;
}

// Одно действие одного танка за такт. Мьютекс берёт вызывающий worker_loop
void tank_step(World *w, int idx, int slot) {
    static const int dx4[4] = {1, -1, 0, 0};
    static const int dy4[4] = {0, 0, 1, -1};
    Tank *t = &w->tanks[idx];
    unsigned *rng = &w->rng_state[slot];

    if (!t->alive) {
        return; // Уничтоженный танк больше не перемещается
    }

    if (w->cfg.move == MOVE_RANDOM || rng_range(rng, 100) < 20) {
        int dir = rng_range(rng, 4);
        t->dx = dx4[dir];
        t->dy = dy4[dir];
    }
    int nx = t->x + t->dx;
    int ny = t->y + t->dy;

    if (cell_free(w, idx, nx, ny)) {
        add_event(w, "Танк %d: (%d,%d) -> (%d,%d)", t->id, t->x, t->y, nx, ny);
        t->x = nx;
        t->y = ny;
        t->moves++;
        w->stats.tank_moves++;
    } else {
        int dir = rng_range(rng, 4);
        t->dx = dx4[dir];
        t->dy = dy4[dir];
        add_event(w, "Танк %d: упёрся в границу/препятствие, меняет курс", t->id);
    }
}

// Одно действие одного орудия за такт: наблюдение, выбор точки
// прицеливания, выстрел. Мьютекс, как и у танка, берёт вызывающий
void gun_step(World *w, int idx, int slot) {
    Gun *g = &w->guns[idx];
    unsigned *rng = &w->rng_state[slot];

    if (g->ammo <= 0) {
        return;
    }

    // Ищем ближайшего живого танка в пределах дальности наблюдения
    int best_idx = -1, best_dist = 999999;
    for (int j = 0; j < w->n_tanks; j++) {
        Tank *t = &w->tanks[j];
        if (!t->alive) {
            continue;
        }
        int dx = t->x - g->x, dy = t->y - g->y;
        int dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        if (dist < best_dist && dist <= g->obs_range) {
            best_dist = dist;
            best_idx = j; // Индекс в массиве, а не id: id начинается с единицы
        }
    }

    if (best_idx < 0) {
        if (g->target_id != -1) {
            add_event(w, "Орудие %d: цель потеряна", g->id);
        }
        g->target_id = -1;
        return;
    }

    // Наблюдение цели происходит и во время перезарядки
    Tank *target = &w->tanks[best_idx];
    g->target_id = target->id;
    g->last_seen_x = target->x;
    g->last_seen_y = target->y;
    w->stats.observations++;
    add_event(w, "Орудие %d: наблюдает танк %d в (%d,%d), дальность %d", g->id, target->id, target->x, target->y,
              best_dist);

    if (w->tick < g->ready_tick) {
        add_event(w, "Орудие %d: перезарядка, готово к такту %d", g->id, g->ready_tick);
        return;
    }

    // Выбор точки прицеливания: по условию задачи стреляем не обязательно
    // в клетку танка, а туда, где он окажется к моменту разрыва
    int ax = g->last_seen_x;
    int ay = g->last_seen_y;
    if (g->aim == AIM_PREDICT) {
        ax += target->dx * g->flight_ticks;
        ay += target->dy * g->flight_ticks;
    }
    // Точность: случайный разброс вокруг расчётной точки
    if (g->spread > 0) {
        ax += rng_range(rng, 2 * g->spread + 1) - g->spread;
        ay += rng_range(rng, 2 * g->spread + 1) - g->spread;
    }
    // Точка прицеливания не выходит за поле
    ax = ax < 0 ? 0 : (ax >= w->cfg.field_w ? w->cfg.field_w - 1 : ax);
    ay = ay < 0 ? 0 : (ay >= w->cfg.field_h ? w->cfg.field_h - 1 : ay);

    // Ищем свободный слот для снаряда
    int sh = -1;
    for (int k = 0; k < MAX_SHELLS; k++) {
        if (!w->shells[k].active) {
            sh = k;
            break;
        }
    }
    if (sh < 0) {
        add_event(w, "Орудие %d: все снаряды в полёте, выстрел отложен", g->id);
        return;
    }

    Shell *s = &w->shells[sh];
    s->active = 1;
    s->gun_id = g->id;
    s->target_x = ax;
    s->target_y = ay;
    s->impact_tick = w->tick + g->flight_ticks;
    s->dmg_direct = g->dmg_direct;
    s->dmg_splash = g->dmg_splash;
    s->blast_radius = g->blast_radius;
    s->aimed_at_id = target->id;
    g->ammo--; // Один выстрел расходует ровно один снаряд
    g->ready_tick = w->tick + g->reload_ticks;
    w->stats.shots_fired++;
    add_event(w, "Орудие %d: ВЫСТРЕЛ по (%d,%d) [%s], разрыв на такте %d, снарядов осталось %d", g->id, ax, ay,
              g->aim == AIM_PREDICT ? "упреждение" : "по последней позиции", s->impact_tick, g->ammo);
}

void network_make_tick(const World *w, int slot, Msg *m) {
    memset(m, 0, sizeof(*m));
    m->tick = w->tick;
    m->slot = slot;
    m->cfg = w->cfg;
    m->n_tanks = w->n_tanks;
    m->n_guns = w->n_guns;
    m->rng = w->rng_state[slot];
    memcpy(m->field, w->field, sizeof(m->field));
    memcpy(m->tanks, w->tanks, sizeof(m->tanks));
    memcpy(m->guns, w->guns, sizeof(m->guns));
}

int network_report_valid(const World *w, const Msg *m, int slot) {
    if (slot < 0 || slot >= w->n_workers) {
        return 0;
    }
    int role = slot < w->n_tanks ? ROLE_TANK : ROLE_GUN;
    int idx = role == ROLE_TANK ? slot : slot - w->n_tanks;
    return m->slot == slot && m->role == role && m->idx == idx && m->tick == w->tick;
}

static int network_move_ok(const World *w, const Tank *old_t, const Tank *new_t) {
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

void network_apply_report(World *w, const Msg *m) {
    int accepted = 1;
    if (m->role == ROLE_TANK) {
        Tank *tank = &w->tanks[m->idx];
        if (tank->alive && network_move_ok(w, tank, &m->tanks[m->idx])) {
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

void network_make_report(const Msg *tick, Role role, int idx, int slot, Msg *report) {
    World local;
    memset(&local, 0, sizeof(local));
    local.cfg = tick->cfg;
    local.tick = tick->tick;
    local.n_tanks = tick->n_tanks;
    local.n_guns = tick->n_guns;
    memcpy(local.field, tick->field, sizeof(local.field));
    memcpy(local.tanks, tick->tanks, sizeof(local.tanks));
    memcpy(local.guns, tick->guns, sizeof(local.guns));
    local.rng_state[slot] = tick->rng;

    if (role == ROLE_TANK) {
        tank_step(&local, idx, slot);
    } else {
        gun_step(&local, idx, slot);
    }

    memset(report, 0, sizeof(*report));
    report->role = role;
    report->idx = idx;
    report->slot = slot;
    report->tick = local.tick;
    report->rng = local.rng_state[slot];
    report->delta = local.stats;
    memcpy(report->tanks, local.tanks, sizeof(report->tanks));
    memcpy(report->guns, local.guns, sizeof(report->guns));
    for (int i = 0; i < MAX_SHELLS; i++) {
        if (local.shells[i].active) {
            report->fired = 1;
            report->shell = local.shells[i];
            break;
        }
    }
    report->n_events = local.n_events < 4 ? local.n_events : 4;
    for (int i = 0; i < report->n_events; i++) {
        snprintf(report->events[i], EVENT_LEN, "%s", local.events[i]);
    }
}

void network_make_frame(const World *w, Frame *frame) {
    memset(frame, 0, sizeof(*frame));
    frame->cfg = w->cfg;
    frame->tick = w->tick;
    frame->end_reason = w->end_reason;
    frame->n_tanks = w->n_tanks;
    frame->n_guns = w->n_guns;
    frame->stats = w->stats;
    frame->n_events = w->n_events;
    memcpy(frame->field, w->field, sizeof(frame->field));
    memcpy(frame->tanks, w->tanks, sizeof(frame->tanks));
    memcpy(frame->guns, w->guns, sizeof(frame->guns));
    memcpy(frame->shells, w->shells, sizeof(frame->shells));
    memcpy(frame->events, w->events, sizeof(frame->events));
}

int network_show_frame(const Frame *frame) {
    World local;
    memset(&local, 0, sizeof(local));
    local.cfg = frame->cfg;
    local.cfg.quiet = 0;
    local.tick = frame->tick;
    local.end_reason = frame->end_reason;
    local.n_tanks = frame->n_tanks;
    local.n_guns = frame->n_guns;
    local.stats = frame->stats;
    local.n_events = frame->n_events;
    memcpy(local.field, frame->field, sizeof(local.field));
    memcpy(local.tanks, frame->tanks, sizeof(local.tanks));
    memcpy(local.guns, frame->guns, sizeof(local.guns));
    memcpy(local.shells, frame->shells, sizeof(local.shells));
    memcpy(local.events, frame->events, sizeof(local.events));
    draw_field(&local);
    if (local.end_reason == END_NONE) {
        return 0;
    }
    my_print("\nПричина завершения: %s\n", end_reason_text(local.end_reason));
    print_stats(&local);
    return 1;
}

// Обновление снарядов
void update_shells(World *w) {
    for (int i = 0; i < MAX_SHELLS; i++) {
        Shell *s = &w->shells[i];
        if (!s->active || s->impact_tick > w->tick) {
            continue;
        }
        s->active = 0;

        int outcome = 0; // 0 промах, 1 близкий, 2 прямое
        for (int j = 0; j < w->n_tanks; j++) {
            Tank *t = &w->tanks[j];
            if (!t->alive) {
                continue;
            }
            int dist = abs(t->x - s->target_x) + abs(t->y - s->target_y);

            if (dist == 0) {
                t->hp -= s->dmg_direct;
                outcome = 2;
                add_event(w, "Разрыв (%d,%d): ПРЯМОЕ ПОПАДАНИЕ в танк %d в (%d,%d), урон %d, прочность %d/%d",
                          s->target_x, s->target_y, t->id, t->x, t->y, s->dmg_direct, t->hp > 0 ? t->hp : 0,
                          t->hp_max);
            } else if (dist <= s->blast_radius) {
                // Урон близкого разрыва убывает с расстоянием от эпицентра
                int dmg = s->dmg_splash - (dist - 1);
                if (dmg < 1) {
                    dmg = 1;
                }
                t->hp -= dmg;
                if (outcome < 1) {
                    outcome = 1;
                }
                add_event(w,
                          "Разрыв (%d,%d): близкий разрыв у танка %d в (%d,%d), расстояние %d, урон %d, прочность %d/%d",
                          s->target_x, s->target_y, t->id, t->x, t->y, dist, dmg, t->hp > 0 ? t->hp : 0,
                          t->hp_max);
            }

            if (t->hp <= 0) {
                t->hp = 0;
                t->alive = 0;
                w->field[t->y][t->x] = CELL_WRECK;
                w->stats.tanks_destroyed++;
                add_event(w, "Танк %d УНИЧТОЖЕН в (%d,%d), остаётся препятствием", t->id, t->x, t->y);
            }
        }

        if (outcome == 2) {
            w->stats.direct_hits++;
        } else if (outcome == 1) {
            w->stats.near_hits++;
        } else {
            w->stats.misses++;
            // Показываем, где была цель в момент разрыва: снаряд поражает
            // клетку, а не идентификатор цели
            int tx = -1, ty = -1;
            for (int j = 0; j < w->n_tanks; j++) {
                if (w->tanks[j].id == s->aimed_at_id) {
                    tx = w->tanks[j].x;
                    ty = w->tanks[j].y;
                }
            }
            if (tx >= 0) {
                add_event(w, "Разрыв (%d,%d): ПРОМАХ, танк %d в момент разрыва в (%d,%d)", s->target_x, s->target_y,
                          s->aimed_at_id, tx, ty);
            } else {
                add_event(w, "Разрыв (%d,%d): ПРОМАХ, танков рядом нет", s->target_x, s->target_y);
            }
        }
    }
}

// Отрисовка поля
void draw_field(const World *w) {
    if (w->cfg.quiet) {
        return; // Тестовый режим: кадры не рисуем
    }
    my_print("\033[H\033[2J"); // очистка экрана
    my_print("=== Огонь по движущимся танкам | такт %d", w->tick);
    if (w->cfg.max_ticks > 0) {
        my_print(" / %d", w->cfg.max_ticks);
    }
    my_print(" ===\n\n  ");
    for (int x = 0; x < w->cfg.field_w; x++) {
        my_print("%d", x % 10);
    }
    my_print("\n");

    for (int y = 0; y < w->cfg.field_h; y++) {
        my_print("%2d", y);
        for (int x = 0; x < w->cfg.field_w; x++) {
            int drawn = 0;
            for (int i = 0; i < w->n_tanks && !drawn; i++) {
                if (w->tanks[i].alive && w->tanks[i].x == x && w->tanks[i].y == y) {
                    my_print("%d", w->tanks[i].id);
                    drawn = 1;
                }
            }
            for (int i = 0; i < w->n_guns && !drawn; i++) {
                if (w->guns[i].x == x && w->guns[i].y == y) {
                    my_print("G");
                    drawn = 1;
                }
            }
            // Клетки, в которые уже летят снаряды
            for (int i = 0; i < MAX_SHELLS && !drawn; i++) {
                if (w->shells[i].active && w->shells[i].target_x == x && w->shells[i].target_y == y) {
                    my_print("*");
                    drawn = 1;
                }
            }
            if (!drawn) {
                if (w->field[y][x] == CELL_OBSTACLE) {
                    my_print("#");
                } else if (w->field[y][x] == CELL_WRECK) {
                    my_print("X");
                } else {
                    my_print(".");
                }
            }
        }
        my_print("\n");
    }
    my_print("Легенда: # препятствие, G орудие, цифра - танк, X - подбитый, * - точка прицеливания\n");

    my_print("----------------------------------------\n");
    my_print("Орудия:\n");
    for (int i = 0; i < w->n_guns; i++) {
        my_print("  G%d: pos(%d,%d) снарядов:%d цель:%d\n", w->guns[i].id, w->guns[i].x, w->guns[i].y, w->guns[i].ammo,
                 w->guns[i].target_id);
    }

    my_print("Танки:\n");
    for (int i = 0; i < w->n_tanks; i++) {
        if (w->tanks[i].alive) {
            my_print("  T%d: pos(%d,%d) HP:%d/%d\n", w->tanks[i].id, w->tanks[i].x, w->tanks[i].y, w->tanks[i].hp,
                     w->tanks[i].hp_max);
        } else {
            my_print("  T%d: [WRECK] pos(%d,%d)\n", w->tanks[i].id, w->tanks[i].x, w->tanks[i].y);
        }
    }

    my_print("Препятствия: ");
    int cnt = 0;
    for (int y = 0; y < w->cfg.field_h; y++) {
        for (int x = 0; x < w->cfg.field_w; x++) {
            if (w->field[y][x] == CELL_OBSTACLE) {
                my_print("(%d,%d) ", x, y);
                if (++cnt % 6 == 0) {
                    my_print("\n             ");
                }
            }
        }
    }
    if (cnt == 0) {
        my_print("(нет)");
    }
    my_print("\n");

    my_print("----------------------------------------\n");
    my_print("События такта %d:\n", w->tick);
    if (w->n_events == 0) {
        my_print("  (нет)\n");
    }
    for (int i = 0; i < w->n_events; i++) {
        my_print("  > %s\n", w->events[i]);
    }
    my_print("----------------------------------------\n");
}

// Проверка летящих снарядов
int shells_in_flight(const World *w) {
    for (int i = 0; i < MAX_SHELLS; i++) {
        if (w->shells[i].active) {
            return 1;
        }
    }
    return 0;
}

// Вывод статистики
void print_stats(const World *w) {
    my_print("\n=== Статистика ===\n");
    my_print("Выстрелов: %d\n", w->stats.shots_fired);
    my_print("Прямых попаданий: %d\n", w->stats.direct_hits);
    my_print("Близких разрывов: %d\n", w->stats.near_hits);
    my_print("Промахов: %d\n", w->stats.misses);
    my_print("Уничтожено танков: %d из %d\n", w->stats.tanks_destroyed, w->n_tanks);
    my_print("Перемещений танков: %d\n", w->stats.tank_moves);
    my_print("Фактов наблюдения цели: %d\n", w->stats.observations);
    if (w->stats.shots_fired > 0) {
        my_print("Доля прямых попаданий: %d%%\n", w->stats.direct_hits * 100 / w->stats.shots_fired);
    }
}

// Проверка условий естественного завершения
int check_natural_end(World *w) {
    int alive = 0;
    for (int i = 0; i < w->n_tanks; i++) {
        if (w->tanks[i].alive) {
            alive++;
        }
    }
    if (alive == 0) {
        w->end_reason = END_ALL_DESTROYED;
        return 1;
    }

    int total_ammo = 0;
    for (int i = 0; i < w->n_guns; i++) {
        total_ammo += w->guns[i].ammo;
    }
    // Ждём разрывов: пока снаряд летит, танк ещё может быть уничтожен
    if (total_ammo == 0 && !shells_in_flight(w)) {
        w->end_reason = END_NO_AMMO;
        return 1;
    }

    // max_ticks == 0 => режим без ограничения, выход только по сигналу
    if (w->cfg.max_ticks > 0 && w->tick >= w->cfg.max_ticks) {
        w->end_reason = END_TICK_LIMIT;
        return 1;
    }
    return 0;
}

const char *end_reason_text(int reason) {
    switch (reason) {
    case END_ALL_DESTROYED:
        return "все танки уничтожены";
    case END_NO_AMMO:
        return "исчерпаны боеприпасы";
    case END_TICK_LIMIT:
        return "достигнут предел тактов";
    case END_INTERRUPTED:
        return "прервано пользователем (сигнал)";
    case END_CONNECTION_LOST:
        return "потеряно соединение с участником";
    default:
        return "не определена";
    }
}

// Журнал результатов. Пишется через open()/write() по дескриптору, без stdio
void write_log(const World *w, const char *mode) {
    int fd = open(w->cfg.log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) {
        my_print("Не открывается журнал '%s'\n", w->cfg.log_path);
        return;
    }
    char buf[1024];
    int n = snprintf(buf, sizeof(buf),
                     "=== ОТЧЕТ О СИМУЛЯЦИИ ===\n"
                     "Режим взаимодействия: %s\n"
                     "Зерно ГСЧ: %u\n"
                     "Танков %d, орудий %d, препятствий %d, прочность %d, снарядов %d\n"
                     "Причина завершения: %s\n"
                     "Тактов: %d\n"
                     "Выстрелов: %d\n"
                     "Прямых попаданий: %d\n"
                     "Близких разрывов: %d\n"
                     "Промахов: %d\n"
                     "Уничтожено танков: %d из %d\n\n",
                     mode, w->cfg.seed, w->n_tanks, w->n_guns, w->cfg.num_obstacles, w->cfg.tank_hp, w->cfg.gun_ammo,
                     end_reason_text(w->end_reason), w->tick, w->stats.shots_fired, w->stats.direct_hits,
                     w->stats.near_hits, w->stats.misses, w->stats.tanks_destroyed, w->n_tanks);
    if (n > 0) {
        write(fd, buf, (size_t) n < sizeof(buf) ? (size_t) n : sizeof(buf) - 1);
    }
    close(fd);
    my_print("\n[Журнал дописан в %s]\n", w->cfg.log_path);
}
