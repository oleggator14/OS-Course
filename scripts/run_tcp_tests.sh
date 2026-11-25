#!/usr/bin/env bash
# Короткая проверка TCP-варианта на существующих конфигурациях.
set -u
cd "$(dirname "$0")/.."
mkdir -p tests/out

PASS=0
FAIL=0

run_case() {
    local name="$1" want="$2" port="$3" observer="${4:-0}"
    local cfg="tests/$name.conf"
    local tanks guns server observer_pid=""
    tanks=$(sed -n 's/^[[:space:]]*tanks[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$cfg")
    guns=$(sed -n 's/^[[:space:]]*guns[[:space:]]*=[[:space:]]*\([0-9]\+\).*/\1/p' "$cfg")

    timeout 30 ./tankfire_tcp_server 127.0.0.1 "$port" --config "$cfg" --log /dev/null \
        >"tests/out/tcp_$name.txt" 2>&1 &
    server=$!
    sleep 0.2
    if [ "$observer" -eq 1 ]; then
        ./tankfire_tcp_observer 127.0.0.1 "$port" >"tests/out/tcp_observer.txt" 2>&1 &
        observer_pid=$!
        sleep 0.1
    fi
    for ((i = 0; i < tanks; i++)); do
        ./tankfire_tcp_worker 127.0.0.1 "$port" tank >"tests/out/tcp_${name}_tank$i.txt" 2>&1 &
    done
    for ((i = 0; i < guns; i++)); do
        ./tankfire_tcp_worker 127.0.0.1 "$port" gun >"tests/out/tcp_${name}_gun$i.txt" 2>&1 &
    done

    wait "$server"
    local rc=$?
    wait 2>/dev/null
    if [ "$rc" -eq 0 ] && grep -q "Причина: $want" "tests/out/tcp_$name.txt"; then
        echo "  [ OK ] $name: $want"
        PASS=$((PASS + 1))
    else
        echo "  [FAIL] $name"
        FAIL=$((FAIL + 1))
    fi
    if [ -n "$observer_pid" ] && grep -q "Причина завершения: $want" tests/out/tcp_observer.txt; then
        echo "  [ OK ] наблюдатель получил итог"
        PASS=$((PASS + 1))
    elif [ -n "$observer_pid" ]; then
        echo "  [FAIL] наблюдатель не получил итог"
        FAIL=$((FAIL + 1))
    fi
}

make --no-print-directory all >/dev/null || exit 1
echo "=== TCP-тесты ==="
run_case duel "все танки уничтожены" 45701 1
run_case no_ammo "исчерпаны боеприпасы" 45702
run_case limit "достигнут предел тактов" 45703 1
echo "Пройдено: $PASS, не пройдено: $FAIL"
[ "$FAIL" -eq 0 ]
