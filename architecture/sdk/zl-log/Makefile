# libzl-log + zl-logd + zl-log: PC (ya arm64 board) pe build aur test.
#   make         -> build/libzl-log.a, build/zl-logd, build/zl-log, build/zl-log-test
#   make test    -> 6 tests + CLI check
#   make asan    -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
CPPFLAGS += -Iinclude -I$(RING)/include
LDLIBS   += -pthread
B = build
RING_SRC = $(RING)/src/zl_ring.c
LIB_SRC  = src/zl_log.c $(RING_SRC)

all: $(B)/libzl-log.a $(B)/zl-logd $(B)/zl-log $(B)/zl-log-test
$(B):
	mkdir -p $(B)
$(B)/libzl-log.a: $(LIB_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c src/zl_log.c -o $(B)/zl_log.o
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $(RING_SRC) -o $(B)/zl_ring.o
	$(AR) rcs $@ $(B)/zl_log.o $(B)/zl_ring.o
$(B)/zl-logd: zl-logd.c src/zl_logd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-logd.c src/zl_logd.c $(LDFLAGS) -o $@
$(B)/zl-log: zl-log.c $(B)/libzl-log.a | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-log.c $(B)/libzl-log.a $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-log-test: tests/zl-log-test.c src/zl_logd.c $(LIB_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-log-test.c src/zl_logd.c $(LIB_SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-log-test $(B)/zl-log
	./$(B)/zl-log-test
	sh tests/cli-test.sh
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-log-test.c src/zl_logd.c $(LIB_SRC) $(LDLIBS) -o $(B)/zl-log-test-asan
	./$(B)/zl-log-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
