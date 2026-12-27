# libzl-ring: PC (ya arm64 board) pe build aur test.
#   make            -> libzl-ring.a, zl-ring-test, zl-ring-bench
#   make test       -> data plane tests (N = 1000000) + control socket tests (root ho to ijazat wale bhi) + crash tests
#   make asan       -> AddressSanitizer + UBSan ke saath dono tests
#   make bench      -> latency bench (spin aur futex, 1 kHz, 3000 samples)
# arm64 cross: make CC=aarch64-linux-gnu-gcc LDFLAGS=-static
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude -Iproto
B = build

all: $(B)/libzl-ring.a $(B)/zl-ring-test $(B)/zl-ring-ctl-test $(B)/zl-ring-crash-test $(B)/zl-ring-bench

OBJ = $(B)/zl_ring.o $(B)/zl_ring_server.o $(B)/zl_ring_client.o $(B)/zl_ring_stream.o $(B)/zl_ring_proto.o

$(B):
	mkdir -p $(B)
HDRS = include/zl_ring.h include/zl_ring_hot.h include/zl_ring_ctl.h proto/zl_ring_proto.h
$(B)/%.o: src/%.c $(HDRS) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(B)/zl_ring_proto.o: proto/zl_ring_proto.c $(HDRS) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(B)/libzl-ring.a: $(OBJ)
	$(AR) rcs $@ $^
$(B)/zl-ring-ctl-test: tests/zl-ring-ctl-test.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $< $(B)/libzl-ring.a $(LDFLAGS) -o $@
$(B)/zl-ring-crash-test: tests/zl-ring-crash-test.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $< $(B)/libzl-ring.a $(LDFLAGS) -o $@
$(B)/zl-ring-test: tests/zl-ring-test.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(B)/libzl-ring.a $(LDFLAGS) -o $@
$(B)/zl-ring-bench: bench/zl-ring-bench.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(B)/libzl-ring.a $(LDFLAGS) -o $@

test: $(B)/zl-ring-test $(B)/zl-ring-ctl-test $(B)/zl-ring-crash-test
	./$(B)/zl-ring-test
	./$(B)/zl-ring-ctl-test
	./$(B)/zl-ring-crash-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-ring-test.c src/zl_ring.c -o $(B)/zl-ring-test-asan
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined -pthread tests/zl-ring-ctl-test.c src/*.c proto/zl_ring_proto.c -o $(B)/zl-ring-ctl-test-asan
	./$(B)/zl-ring-test-asan 200000
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined -pthread tests/zl-ring-crash-test.c src/*.c proto/zl_ring_proto.c -o $(B)/zl-ring-crash-test-asan
	./$(B)/zl-ring-ctl-test-asan 100000
	./$(B)/zl-ring-crash-test-asan
bench: $(B)/zl-ring-bench
	./$(B)/zl-ring-bench -m spin -r 1000 -n 3000
	./$(B)/zl-ring-bench -m futex -r 1000 -n 3000
clean:
	rm -rf $(B)
.PHONY: all test asan bench clean
