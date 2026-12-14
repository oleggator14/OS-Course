CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -g
# -lrt для shm_open, -pthread для POSIX-семафоров
LDFLAGS = -lrt -pthread

COMMON = src/sim.c src/cli.c src/ipc.c
HDR    = src/sim.h
NET_COMMON = $(COMMON) src/net.c
NET_HDR    = $(HDR) src/net.h
UDP_COMMON = $(NET_COMMON) src/udp.c
UDP_HDR    = $(NET_HDR) src/udp.h

# Вариант 1 -- fork + именованные семафоры + разделяемая память
# Вариант 2 -- fork + неименованные семафоры в разделяемой памяти
# Вариант 3 -- независимые программы, именованные семафоры + разделяемая память
# Вариант 4 -- независимые программы, именованные семафоры + очереди сообщений
# ДЗ4 -- TCP-сервер, сетевые участники и наблюдатели
all: tankfire tankfire_unnamed tankfire_coord tankfire_worker tankfire_mq_coord tankfire_mq_worker \
	 tankfire_tcp_server tankfire_tcp_worker tankfire_tcp_observer tankfire_udp_server tankfire_udp_worker \
	 tankfire_udp_observer

tankfire: src/main.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/main.c $(COMMON) $(LDFLAGS)

tankfire_unnamed: src/main_unnamed.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/main_unnamed.c $(COMMON) $(LDFLAGS)

tankfire_coord: src/coord.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/coord.c $(COMMON) $(LDFLAGS)

tankfire_worker: src/worker.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/worker.c $(COMMON) $(LDFLAGS)

tankfire_mq_coord: src/mq_coord.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/mq_coord.c $(COMMON) $(LDFLAGS)

tankfire_mq_worker: src/mq_worker.c $(COMMON) $(HDR)
	$(CC) $(CFLAGS) -o $@ src/mq_worker.c $(COMMON) $(LDFLAGS)

tankfire_tcp_server: src/tcp_server.c $(NET_COMMON) $(NET_HDR)
	$(CC) $(CFLAGS) -o $@ src/tcp_server.c $(NET_COMMON) $(LDFLAGS)

tankfire_tcp_worker: src/tcp_worker.c $(NET_COMMON) $(NET_HDR)
	$(CC) $(CFLAGS) -o $@ src/tcp_worker.c $(NET_COMMON) $(LDFLAGS)

tankfire_tcp_observer: src/tcp_observer.c $(NET_COMMON) $(NET_HDR)
	$(CC) $(CFLAGS) -o $@ src/tcp_observer.c $(NET_COMMON) $(LDFLAGS)

tankfire_udp_server: src/udp_server.c $(UDP_COMMON) $(UDP_HDR)
	$(CC) $(CFLAGS) -o $@ src/udp_server.c $(UDP_COMMON) $(LDFLAGS)

tankfire_udp_worker: src/udp_worker.c $(UDP_COMMON) $(UDP_HDR)
	$(CC) $(CFLAGS) -o $@ src/udp_worker.c $(UDP_COMMON) $(LDFLAGS)

tankfire_udp_observer: src/udp_observer.c $(UDP_COMMON) $(UDP_HDR)
	$(CC) $(CFLAGS) -o $@ src/udp_observer.c $(UDP_COMMON) $(LDFLAGS)

# Прогон тестовых наборов по всем вариантам
test: all
	./scripts/run_tests.sh

test-tcp: all
	./scripts/run_tcp_tests.sh

test-udp: all
	./scripts/run_udp_tests.sh

# Удаление объектов IPC, оставшихся после kill -9
ipc-clean:
	-rm -f /dev/shm/tankfire_shm /dev/shm/tankfire_shm_unnamed /dev/shm/sem.tankfire_*
	-rm -f /dev/mqueue/tankfire_*

clean: ipc-clean
	rm -rf tests/out
	rm -f tankfire tankfire_unnamed tankfire_coord tankfire_worker \
	      tankfire_mq_coord tankfire_mq_worker tankfire_tcp_server \
	      tankfire_tcp_worker tankfire_tcp_observer tankfire_udp_server \
	      tankfire_udp_worker tankfire_udp_observer tankfire.log

.PHONY: all clean ipc-clean test test-tcp test-udp
