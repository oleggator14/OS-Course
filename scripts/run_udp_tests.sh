#!/usr/bin/env bash
# Проверка UDP-участников, наблюдателей и причин завершения.
set -u
cd "$(dirname "$0")/.."
mkdir -p tests/out

PASS=0
FAIL=0
WORKERS=()

ok() {
    echo "  [ OK ] $1"
    PASS=$((PASS + 1))
}

bad() {
    echo "  [FAIL] $1"
    FAIL=$((FAIL + 1))
}

cleanup() {
    for pid in $(jobs -pr); do
        kill "$pid" 2>/dev/null
    done
    wait 2>/dev/null
}
trap cleanup EXIT

start_workers() {
    local name="$1" port="$2" prefix="$3"
    local cfg="tests/$name.conf" tanks guns
    tanks=$(sed -n 's/^[[:space:]]*tanks[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$cfg")
    guns=$(sed -n 's/^[[:space:]]*guns[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$cfg")
    WORKERS=()
    for ((i = 0; i < tanks; i++)); do
        ./tankfire_udp_worker 127.0.0.1 "$port" tank >"tests/out/${prefix}_tank$i.txt" 2>&1 &
        WORKERS+=("$!")
    done
    for ((i = 0; i < guns; i++)); do
        ./tankfire_udp_worker 127.0.0.1 "$port" gun >"tests/out/${prefix}_gun$i.txt" 2>&1 &
        WORKERS+=("$!")
    done
}

wait_workers() {
    for pid in "${WORKERS[@]}"; do
        wait "$pid" 2>/dev/null || true
    done
    WORKERS=()
}

run_case() {
    local name="$1" want="$2" port="$3" with_observer="${4:-0}"
    local server observer="" rc
    timeout 30 ./tankfire_udp_server 127.0.0.1 "$port" --config "tests/$name.conf" --log /dev/null \
        >"tests/out/udp_$name.txt" 2>&1 &
    server=$!
    sleep 0.2
    if [ "$with_observer" -eq 1 ]; then
        ./tankfire_udp_observer 127.0.0.1 "$port" >"tests/out/udp_${name}_observer.txt" 2>&1 &
        observer=$!
        sleep 0.1
    fi
    start_workers "$name" "$port" "udp_$name"
    wait "$server"
    rc=$?
    wait_workers
    if [ -n "$observer" ]; then
        wait "$observer" 2>/dev/null || true
    fi

    if [ "$rc" -eq 0 ] && grep -q "Причина: $want" "tests/out/udp_$name.txt"; then
        ok "$name: $want"
    else
        bad "$name: ожидалось '$want'"
    fi
    if [ -n "$observer" ] && grep -q "Причина завершения: $want" "tests/out/udp_${name}_observer.txt"; then
        ok "$name: наблюдатель получил итог"
    elif [ -n "$observer" ]; then
        bad "$name: наблюдатель не получил итог"
    fi
}

run_observer_switch() {
    local port=45953 server first second late first_tick
    timeout 30 ./tankfire_udp_server 127.0.0.1 "$port" --config tests/limit.conf --ticks 40 --delay 100 \
        --log /dev/null >tests/out/udp_switch.txt 2>&1 &
    server=$!
    sleep 0.2
    ./tankfire_udp_observer 127.0.0.1 "$port" >tests/out/udp_switch_first.txt 2>&1 &
    first=$!
    ./tankfire_udp_observer 127.0.0.1 "$port" >tests/out/udp_switch_second.txt 2>&1 &
    second=$!
    sleep 0.1
    start_workers limit "$port" udp_switch
    sleep 0.5
    kill -TERM "$first"
    wait "$first" 2>/dev/null || true
    sleep 2
    ./tankfire_udp_observer 127.0.0.1 "$port" >tests/out/udp_switch_late.txt 2>&1 &
    late=$!
    wait "$server"
    wait_workers
    wait "$second" 2>/dev/null || true
    wait "$late" 2>/dev/null || true

    grep -q 'Причина: достигнут предел тактов' tests/out/udp_switch.txt &&
        ok "смена наблюдателей не остановила расчёт" || bad "расчёт остановился при смене наблюдателей"
    grep -Eq 'Наблюдатель [1-4] отключён' tests/out/udp_switch.txt &&
        ok "освобождён слот отключённого наблюдателя" || bad "слот наблюдателя не освобождён"
    grep -q 'Причина завершения: достигнут предел тактов' tests/out/udp_switch_second.txt &&
        ok "оставшийся наблюдатель получил итог" || bad "оставшийся наблюдатель не получил итог"
    grep -q 'Причина завершения: достигнут предел тактов' tests/out/udp_switch_late.txt &&
        ok "новый наблюдатель получил итог" || bad "новый наблюдатель не получил итог"
    first_tick=$(sed -n 's/.*| такт \([0-9][0-9]*\).*/\1/p' tests/out/udp_switch_late.txt | head -n 1)
    if [ -n "$first_tick" ] && [ "$first_tick" -gt 0 ]; then
        ok "новый наблюдатель получил текущий кадр"
    else
        bad "новый наблюдатель не получил текущий кадр"
    fi
}

run_signal_case() {
    local port=45954 server observer rc
    ./tankfire_udp_server 127.0.0.1 "$port" --config tests/limit.conf --ticks 0 --delay 100 --range 1 \
        --log /dev/null >tests/out/udp_signal.txt 2>&1 &
    server=$!
    sleep 0.2
    ./tankfire_udp_observer 127.0.0.1 "$port" >tests/out/udp_signal_observer.txt 2>&1 &
    observer=$!
    sleep 0.1
    start_workers limit "$port" udp_signal
    sleep 0.6
    kill -INT "$server"
    wait "$server"
    rc=$?
    wait_workers
    wait "$observer" 2>/dev/null || true

    if [ "$rc" -eq 0 ] && grep -q 'Причина: прервано пользователем (сигнал)' tests/out/udp_signal.txt; then
        ok "UDP-сервер завершён SIGINT при --ticks 0"
    else
        bad "UDP-сервер не завершён SIGINT"
    fi
    grep -q 'Причина завершения: прервано пользователем (сигнал)' tests/out/udp_signal_observer.txt &&
        ok "наблюдатель получил итог после SIGINT" || bad "наблюдатель не получил итог после SIGINT"
}

make --no-print-directory all >/dev/null || exit 1
echo "=== UDP-тесты ==="
run_case duel "все танки уничтожены" 45950 1
run_case no_ammo "исчерпаны боеприпасы" 45951
run_case limit "достигнут предел тактов" 45952 1
run_observer_switch
run_signal_case
echo "Пройдено: $PASS, не пройдено: $FAIL"
[ "$FAIL" -eq 0 ]
