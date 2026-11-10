#!/usr/bin/env bash
# Запуск варианта 3 или 4 одной командой: поднимает координатора и всех
# участников, вывод участников складывает в tests/out. Вручную то же
# самое делается запуском каждой программы в своём терминале.
#
# Использование: ./scripts/demo34.sh 3|4 [опции координатора]
#   ./scripts/demo34.sh 3 --tanks 3 --guns 1 --ticks 20
#   ./scripts/demo34.sh 4 --config tests/duel.conf

set -u
cd "$(dirname "$0")/.."

V="${1:-3}"
shift
if [ "$V" = "3" ]; then
    COORD=./tankfire_coord
    WORKER=./tankfire_worker
else
    COORD=./tankfire_mq_coord
    WORKER=./tankfire_mq_worker
fi

# Сколько участников запускать: из аргументов, иначе из файла конфигурации,
# иначе значения по умолчанию. Их должно быть ровно столько, сколько ждёт
# координатор, иначе лишние будут отвергнуты, а недостающих он не дождётся
TANKS=3
GUNS=1
A=("$@")
for ((i = 0; i < ${#A[@]}; i++)); do
    case "${A[i]}" in
        --tanks) TANKS="${A[i + 1]}" ;;
        --guns) GUNS="${A[i + 1]}" ;;
        --config)
            C="${A[i + 1]}"
            T=$(sed -n 's/^[[:space:]]*tanks[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$C")
            G=$(sed -n 's/^[[:space:]]*guns[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$C")
            [ -n "$T" ] && TANKS="$T"
            [ -n "$G" ] && GUNS="$G"
            ;;
    esac
done

make --no-print-directory all >/dev/null || exit 1
make --no-print-directory ipc-clean >/dev/null 2>&1
mkdir -p tests/out
rm -f tests/out/v${V}_*.log

echo ">>> Вариант $V: координатор, танков $TANKS, орудий $GUNS"
$COORD "$@" &
CPID=$!
sleep 1 # Даём координатору создать объекты IPC

for ((t = 1; t <= TANKS; t++)); do
    $WORKER tank > "tests/out/v${V}_tank$t.log" 2>&1 &
    sleep 0.15
done
for ((g = 1; g <= GUNS; g++)); do
    $WORKER gun > "tests/out/v${V}_gun$g.log" 2>&1 &
    sleep 0.15
done

wait $CPID
wait 2>/dev/null
echo
echo ">>> Вывод независимых процессов-участников:"
cat tests/out/v${V}_*.log
