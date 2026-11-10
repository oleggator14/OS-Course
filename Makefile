CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -g
# -lrt для shm_open, -pthread для POSIX-семафоров
LDFLAGS = -lrt -pthread

COMMON = src/sim.c src/cli.c src/ipc.c
HDR    = src/sim.h

# Вариант 1 -- fork + именованные семафоры + разделяемая память
# Вариант 2 -- fork + неименованные семафоры в разделяемой памяти
# Вариант 3 -- независимые программы, именованные семафоры + разделяемая память
# Вариант 4 -- независимые программы, именованные семафоры + очереди сообщений
all: tankfire tankfire_unnamed tankfire_coord tankfire_worker tankfire_mq_coord tankfire_mq_worker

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

# Прогон тестовых наборов по всем вариантам
test: all
	./scripts/run_tests.sh

# Удаление объектов IPC, оставшихся после kill -9
ipc-clean:
	-rm -f /dev/shm/tankfire_shm /dev/shm/tankfire_shm_unnamed /dev/shm/sem.tankfire_*
	-rm -f /dev/mqueue/tankfire_*

clean: ipc-clean
	rm -rf tests/out
	rm -f tankfire tankfire_unnamed tankfire_coord tankfire_worker \
	      tankfire_mq_coord tankfire_mq_worker tankfire.log

.PHONY: all clean ipc-clean test
