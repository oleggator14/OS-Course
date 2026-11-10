#!/usr/bin/env bash
# Прогон тестовых наборов по всем четырём вариантам взаимодействия.
# Проверяется:
#   1. три условия естественного завершения на наборах tests/*.conf;
#   2. работа всех четырёх вариантов на одном наборе;
#   3. завершение по сигналу в режиме без ограничения тактов;
#   4. отсутствие зависших процессов и объектов IPC после каждого прогона;
#   5. воспроизводимость при фиксированном seed в режиме --strict;
#   6. отказ на недопустимых аргументах.
#
# Использование: ./scripts/run_tests.sh   (или собственно make test)

set -u
cd "$(dirname "$0")/.."
mkdir -p tests/out

PASS=0
FAIL=0
ok() {
    echo "  [ OK ] $1"
    PASS=$((PASS + 1))
}
bad() {
    echo "  [FAIL] $1"
    FAIL=$((FAIL + 1))
}

# Ожидаемая причина завершения в выводе программы
expect() {
    if grep -q "Причина: $2" "$3"; then
        ok "$1: $2"
    else
        bad "$1: ожидалось '$2', получено: $(grep 'Причина:' "$3" | head -1)"
    fi
}

# Не осталось ли процессов и объектов IPC
clean() {
    local dirty=0
    # Шаблон привязан к началу строки, иначе pgrep находит сам этот скрипт
    pgrep -f '^\./tankfire' >/dev/null 2>&1 && dirty=1
    ls /dev/shm 2>/dev/null | grep -q tankfire && dirty=1
    ls /dev/mqueue 2>/dev/null | grep -q tankfire && dirty=1
    if [ "$dirty" -eq 0 ]; then
        ok "$1: процессы завершены, объекты IPC удалены"
    else
        bad "$1: остались процессы или объекты IPC"
        pgrep -af '^\./tankfire'
        ls /dev/shm /dev/mqueue 2>/dev/null | grep tankfire
    fi
}

echo "=== Сборка ==="
make --no-print-directory all >/dev/null || exit 1
make --no-print-directory ipc-clean >/dev/null 2>&1
echo

echo "=== 1. Условия естественного завершения ==="
for t in duel:"все танки уничтожены" no_ammo:"исчерпаны боеприпасы" limit:"достигнут предел тактов"; do
    name="${t%%:*}"
    want="${t#*:}"
    timeout 120 ./tankfire --config "tests/$name.conf" --log "tests/out/$name.log" >"tests/out/$name.txt" 2>&1
    expect "набор $name" "$want" "tests/out/$name.txt"
done
clean "вариант 1"
echo

echo "=== 2. Один набор на всех четырёх вариантах ==="
timeout 120 ./tankfire --config tests/duel.conf --log tests/out/v1.log >tests/out/v1.txt 2>&1
expect "вариант 1 (fork, именованные семафоры)" "все танки уничтожены" tests/out/v1.txt

timeout 120 ./tankfire_unnamed --config tests/duel.conf --log tests/out/v2.log >tests/out/v2.txt 2>&1
expect "вариант 2 (неименованные семафоры)" "все танки уничтожены" tests/out/v2.txt
clean "вариант 2"

timeout 120 ./scripts/demo34.sh 3 --config tests/duel.conf --log tests/out/v3.log >tests/out/v3.txt 2>&1
expect "вариант 3 (независимые процессы, shm)" "все танки уничтожены" tests/out/v3.txt
clean "вариант 3"

timeout 120 ./scripts/demo34.sh 4 --config tests/duel.conf --log tests/out/v4.log >tests/out/v4.txt 2>&1
expect "вариант 4 (независимые процессы, очереди)" "все танки уничтожены" tests/out/v4.txt
clean "вариант 4"
echo

echo "=== 3. Завершение по сигналу (--ticks 0) ==="
./tankfire --ticks 0 --delay 100 --quiet --log /dev/null >tests/out/sig1.txt 2>&1 &
sleep 2
kill -INT $!
wait $! 2>/dev/null
expect "вариант 1 + SIGINT" "прервано пользователем (сигнал)" tests/out/sig1.txt
clean "вариант 1 после SIGINT"

./tankfire_unnamed --ticks 0 --delay 100 --quiet --log /dev/null >tests/out/sig2.txt 2>&1 &
sleep 2
kill -TERM $!
wait $! 2>/dev/null
expect "вариант 2 + SIGTERM" "прервано пользователем (сигнал)" tests/out/sig2.txt
clean "вариант 2 после SIGTERM"
echo

echo "=== 4. Воспроизводимость и баланс статистики ==="
A=$(timeout 120 ./tankfire --config tests/limit.conf --log /dev/null | grep -A9 '=== Статистика')
B=$(timeout 120 ./tankfire --config tests/limit.conf --log /dev/null | grep -A9 '=== Статистика')
if [ "$A" = "$B" ]; then
    ok "два прогона с одним seed дали одинаковую статистику"
else
    bad "прогоны с одним seed разошлись"
    diff <(echo "$A") <(echo "$B")
fi

# Выстрелов должно быть ровно столько же, сколько исходов разрывов
S=$(echo "$A" | sed -n 's/Выстрелов: //p')
H=$(echo "$A" | sed -n 's/Прямых попаданий: //p')
N=$(echo "$A" | sed -n 's/Близких разрывов: //p')
M=$(echo "$A" | sed -n 's/Промахов: //p')
if [ "$S" -eq $((H + N + M)) ]; then
    ok "баланс статистики: $S выстрелов = $H прямых + $N близких + $M промахов"
else
    bad "баланс не сходится: $S выстрелов против $((H + N + M)) разрывов"
fi
echo

echo "=== 5. Разбор аргументов ==="
./tankfire --tanks 999 --quiet >tests/out/args.txt 2>&1
if [ $? -ne 0 ] && grep -q "должно быть" tests/out/args.txt; then
    ok "недопустимое число танков отвергнуто с диагностикой"
else
    bad "недопустимые аргументы не отвергнуты"
fi
./tankfire --tank 55,3 --quiet >tests/out/args2.txt 2>&1
grep -q "вне поля" tests/out/args2.txt && ok "позиция вне поля отвергнута" || bad "позиция вне поля не отвергнута"
./tankfire --help >/dev/null 2>&1 && ok "--help отрабатывает" || bad "--help не отрабатывает"
echo

echo "=================================="
echo "Пройдено: $PASS, не пройдено: $FAIL"
[ "$FAIL" -eq 0 ]
