// cli.c - разбор параметров запуска: значения по умолчанию,
// конфигурационный файл и аргументы командной строки.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include "sim.h"

// Значения по умолчанию: та же конфигурация, что была зашита в ДЗ2
void config_defaults(Config *c) {
    memset(c, 0, sizeof(*c));
    c->field_w = FIELD_W;
    c->field_h = FIELD_H;
    c->n_tanks = 3;
    c->n_guns = 1;
    c->max_ticks = 30;
    c->tick_delay_ms = 400;
    c->tank_hp = 3;
    c->gun_ammo = 10;
    c->num_obstacles = 15;
    c->obs_range = 12;
    c->flight_ticks = 2;
    c->reload_ticks = 2;
    c->spread = 1;
    c->blast_radius = 1;
    c->dmg_direct = 2;
    c->dmg_splash = 1;
    c->aim = AIM_PREDICT;
    c->move = MOVE_STRAIGHT;
    c->seed = 0; // 0 => взять время при проверке параметров
    snprintf(c->log_path, sizeof(c->log_path), "tankfire.log");
}

// Одна функция обслуживает и опции командной строки, и строки файла,
// поэтому имена параметров не разъедутся между ними
static int config_set(Config *c, const char *key, const char *val) {
    if (!strcmp(key, "width")) {
        c->field_w = atoi(val);
    } else if (!strcmp(key, "height")) {
        c->field_h = atoi(val);
    } else if (!strcmp(key, "tanks")) {
        c->n_tanks = atoi(val);
    } else if (!strcmp(key, "guns")) {
        c->n_guns = atoi(val);
    } else if (!strcmp(key, "ticks")) {
        c->max_ticks = atoi(val);
    } else if (!strcmp(key, "delay")) {
        c->tick_delay_ms = atoi(val);
    } else if (!strcmp(key, "hp")) {
        c->tank_hp = atoi(val);
    } else if (!strcmp(key, "ammo")) {
        c->gun_ammo = atoi(val);
    } else if (!strcmp(key, "obstacles")) {
        c->num_obstacles = atoi(val);
    } else if (!strcmp(key, "range")) {
        c->obs_range = atoi(val);
    } else if (!strcmp(key, "flight")) {
        c->flight_ticks = atoi(val);
    } else if (!strcmp(key, "reload")) {
        c->reload_ticks = atoi(val);
    } else if (!strcmp(key, "spread")) {
        c->spread = atoi(val);
    } else if (!strcmp(key, "blast")) {
        c->blast_radius = atoi(val);
    } else if (!strcmp(key, "dmg")) {
        c->dmg_direct = atoi(val);
    } else if (!strcmp(key, "splash")) {
        c->dmg_splash = atoi(val);
    } else if (!strcmp(key, "aim")) {
        if (strcmp(val, "last") && strcmp(val, "predict")) {
            return -1;
        }
        c->aim = !strcmp(val, "last") ? AIM_LAST_SEEN : AIM_PREDICT;
    } else if (!strcmp(key, "move")) {
        if (strcmp(val, "straight") && strcmp(val, "random")) {
            return -1;
        }
        c->move = !strcmp(val, "random") ? MOVE_RANDOM : MOVE_STRAIGHT;
    } else if (!strcmp(key, "strict")) {
        c->strict = atoi(val);
    } else if (!strcmp(key, "seed")) {
        c->seed = (unsigned) atoi(val);
    } else if (!strcmp(key, "quiet")) {
        c->quiet = atoi(val);
    } else if (!strcmp(key, "log")) {
        snprintf(c->log_path, sizeof(c->log_path), "%s", val);
    } else if (!strcmp(key, "tank")) {
        // Повторяемый параметр: каждое вхождение задаёт ещё один танк
        int i = c->n_tank_pos;
        if (i >= MAX_TANKS || sscanf(val, "%d,%d", &c->tank_x[i], &c->tank_y[i]) != 2) {
            my_print("Позиция танка задаётся как X,Y (получено '%s')\n", val);
            return -1;
        }
        c->n_tank_pos++;
    } else if (!strcmp(key, "gun")) {
        int i = c->n_gun_pos;
        if (i >= MAX_GUNS || sscanf(val, "%d,%d", &c->gun_x[i], &c->gun_y[i]) != 2) {
            my_print("Позиция орудия задаётся как X,Y (получено '%s')\n", val);
            return -1;
        }
        c->n_gun_pos++;
    } else {
        return -1; // Неизвестное имя параметра
    }
    return 0;
}

// Формат построчный: "ключ = значение", строки с '#' пропускаются.
// Читается через open()/read() по дескриптору, без stdio
int config_load_file(Config *c, const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        my_print("Не открывается файл конфигурации '%s'\n", path);
        return -1;
    }
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        my_print("Файл конфигурации '%s' пуст\n", path);
        return -1;
    }
    buf[n] = '\0';

    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        char key[32], val[64];
        // Пробелы вокруг ключа и значения съедает сам формат sscanf
        if (sscanf(line, " %31[^= ] = %63s", key, val) != 2 || key[0] == '#') {
            continue;
        }
        if (config_set(c, key, val) != 0) {
            my_print("Конфигурация: параметр '%s' пропущен\n", key);
        }
    }
    return 0;
}

void print_usage(const char *prog) {
    my_print("Использование: %s [опции]\n", prog);
    my_print("  --config FILE  параметры из файла (ключ = значение)\n");
    my_print("  --width N      ширина поля (5..%d)\n", FIELD_W);
    my_print("  --height N     высота поля (5..%d)\n", FIELD_H);
    my_print("  --tanks N      число танков (1..%d)\n", MAX_TANKS);
    my_print("  --guns N       число орудий (1..%d)\n", MAX_GUNS);
    my_print("  --tank X,Y     начальная позиция танка (можно повторять)\n");
    my_print("  --gun X,Y      начальная позиция орудия (можно повторять)\n");
    my_print("  --hp N         прочность танка\n");
    my_print("  --ammo N       запас снарядов орудия\n");
    my_print("  --obstacles N  число препятствий\n");
    my_print("  --range N      дальность наблюдения\n");
    my_print("  --flight N     задержка между выстрелом и разрывом, тактов\n");
    my_print("  --reload N     перезарядка, тактов\n");
    my_print("  --spread N     точность: разброс точки прицеливания, клеток\n");
    my_print("  --blast N      радиус поражения, клеток\n");
    my_print("  --dmg N        урон прямого попадания\n");
    my_print("  --splash N     урон близкого разрыва\n");
    my_print("  --aim S        наведение: predict (упреждение) или last\n");
    my_print("  --move S       движение: straight или random\n");
    my_print("  --strict       строгий порядок хода: воспроизводимый прогон\n");
    my_print("  --ticks N      предел тактов (0 = без ограничения)\n");
    my_print("  --delay MS     задержка отображения\n");
    my_print("  --seed N       зерно ГСЧ (воспроизводимый прогон)\n");
    my_print("  --log FILE     файл журнала\n");
    my_print("  --quiet        не перерисовывать кадр\n");
    my_print("  --help         эта справка\n");
    my_print("Координаты X,Y отсчитываются от левого верхнего угла\n");
}

// Лежит ли клетка на поле
static int on_field(const Config *c, int x, int y) {
    return x >= 0 && x < c->field_w && y >= 0 && y < c->field_h;
}

// Лучше отказаться на старте, чем писать мусор в разделяемую память:
// позиция вне поля -- это выход за границы массива field у всех участников
static int config_check(Config *c) {
    if (c->field_w < 5 || c->field_w > FIELD_W || c->field_h < 5 || c->field_h > FIELD_H) {
        my_print("Размер поля должен быть от 5x5 до %dx%d\n", FIELD_W, FIELD_H);
        return -1;
    }
    if (c->n_tanks < 1 || c->n_tanks > MAX_TANKS || c->n_guns < 1 || c->n_guns > MAX_GUNS) {
        my_print("Танков должно быть 1..%d, орудий 1..%d\n", MAX_TANKS, MAX_GUNS);
        return -1;
    }
    if (c->obs_range < 1 || c->flight_ticks < 0 || c->reload_ticks < 0 || c->spread < 0 || c->blast_radius < 0 ||
        c->dmg_direct < 1 || c->dmg_splash < 1) {
        my_print("Недопустимые параметры стрельбы\n");
        return -1;
    }
    if (c->tank_hp < 1 || c->gun_ammo < 0 || c->max_ticks < 0 || c->tick_delay_ms < 0) {
        my_print("Недопустимые числовые параметры\n");
        return -1;
    }
    if (c->num_obstacles < 0 || c->num_obstacles > c->field_w * c->field_h / 3) {
        my_print("Препятствий должно быть 0..%d\n", c->field_w * c->field_h / 3);
        return -1;
    }
    if (c->n_tank_pos > c->n_tanks || c->n_gun_pos > c->n_guns) {
        my_print("Задано больше позиций, чем самих сущностей\n");
        return -1;
    }
    for (int i = 0; i < c->n_tank_pos; i++) {
        if (!on_field(c, c->tank_x[i], c->tank_y[i])) {
            my_print("Позиция танка %d,%d вне поля\n", c->tank_x[i], c->tank_y[i]);
            return -1;
        }
    }
    for (int i = 0; i < c->n_gun_pos; i++) {
        if (!on_field(c, c->gun_x[i], c->gun_y[i])) {
            my_print("Позиция орудия %d,%d вне поля\n", c->gun_x[i], c->gun_y[i]);
            return -1;
        }
    }
    if (c->seed == 0) {
        c->seed = (unsigned) time(NULL); // 0 означает "каждый запуск новый"
    }
    return 0;
}

// Параметры применяются по порядку, поэтому указанный последним
// выигрывает, в том числе над файлом.
// Возвращает 0 при успехе, 1 если показана справка, -1 при ошибке
int config_parse_args(Config *c, int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *opt = argv[i];

        if (!strcmp(opt, "--help") || !strcmp(opt, "-h")) {
            print_usage(argv[0]);
            return 1;
        }
        if (!strcmp(opt, "--quiet")) {
            c->quiet = 1;
            continue;
        }
        if (!strcmp(opt, "--strict")) {
            c->strict = 1; // Флаги идут без значения
            continue;
        }
        if (!strcmp(opt, "--async")) {
            c->strict = 0; // Отменяет strict, заданный в файле конфигурации
            continue;
        }
        if (strncmp(opt, "--", 2) != 0 || i + 1 >= argc) {
            my_print("Неизвестный или неполный аргумент: %s (см. --help)\n", opt);
            return -1;
        }

        const char *val = argv[++i]; // Значение идёт следующим аргументом
        int rc = !strcmp(opt, "--config") ? config_load_file(c, val) : config_set(c, opt + 2, val);
        if (rc != 0) {
            my_print("Ошибка в параметре %s\n", opt);
            return -1;
        }
    }
    return config_check(c);
}

void config_print(const Config *c) {
    my_print("Параметры: поле %dx%d, танков %d, орудий %d, препятствий %d\n", c->field_w, c->field_h, c->n_tanks,
             c->n_guns, c->num_obstacles);
    my_print("           прочность %d, снарядов %d, наблюдение %d, полёт %d, перезарядка %d\n", c->tank_hp, c->gun_ammo,
             c->obs_range, c->flight_ticks, c->reload_ticks);
    my_print("           разброс %d, радиус %d, урон %d/%d, наведение %s, движение %s\n", c->spread,
             c->blast_radius, c->dmg_direct, c->dmg_splash, c->aim == AIM_PREDICT ? "predict" : "last",
             c->move == MOVE_RANDOM ? "random" : "straight");
    my_print("           тактов %d, задержка %d мс, seed %u, порядок хода %s\n", c->max_ticks, c->tick_delay_ms,
             c->seed, c->strict ? "строгий" : "асинхронный");
}
