# libzl-ring: PC (ya arm64 board) pe build aur test.
#   make            -> libzl-ring.a, zl-ring-test, zl-ring-bench
#   make test       -> correctness tests (N = 1000000)
#   make asan       -> AddressSanitizer + UBSan ke saath tests
#   make bench      -> latency bench (spin aur futex, 1 kHz, 3000 samples)
# arm64 cross: make CC=aarch64-linux-gnu-gcc LDFLAGS=-static
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude
B = build

all: $(B)/libzl-ring.a $(B)/zl-ring-test $(B)/zl-ring-bench

$(B):
	mkdir -p $(B)
$(B)/zl_ring.o: src/zl_ring.c include/zl_ring.h include/zl_ring_hot.h | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(B)/libzl-ring.a: $(B)/zl_ring.o
	$(AR) rcs $@ $^
$(B)/zl-ring-test: tests/zl-ring-test.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(B)/libzl-ring.a $(LDFLAGS) -o $@
$(B)/zl-ring-bench: bench/zl-ring-bench.c $(B)/libzl-ring.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(B)/libzl-ring.a $(LDFLAGS) -o $@

test: $(B)/zl-ring-test
	./$(B)/zl-ring-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-ring-test.c src/zl_ring.c -o $(B)/zl-ring-test-asan
	./$(B)/zl-ring-test-asan 200000
bench: $(B)/zl-ring-bench
	./$(B)/zl-ring-bench -m spin -r 1000 -n 3000
	./$(B)/zl-ring-bench -m futex -r 1000 -n 3000
clean:
	rm -rf $(B)
.PHONY: all test asan bench clean
