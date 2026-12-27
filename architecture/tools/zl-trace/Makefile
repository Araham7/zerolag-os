# libzl-trace + zl-trace: PC (ya arm64 board) pe build aur test.
#   make         -> build/libzl-trace.a, build/zl-trace, build/zl-trace-test
#   make test    -> 7 tests (7th kernel record sirf tracefs + root pe, jaise QEMU)
#   make asan    -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
CPPFLAGS += -Iinclude -I$(RING)/include
LDLIBS   += -pthread
B = build
LIB_SRC = src/zl_trace.c $(RING)/src/zl_ring.c

all: $(B)/libzl-trace.a $(B)/zl-trace $(B)/zl-trace-test
$(B):
	mkdir -p $(B)
$(B)/libzl-trace.a: $(LIB_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c src/zl_trace.c -o $(B)/zl_trace.o
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $(RING)/src/zl_ring.c -o $(B)/zl_ring.o
	$(AR) rcs $@ $(B)/zl_trace.o $(B)/zl_ring.o
$(B)/zl-trace: zl-trace.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-trace.c $(LDFLAGS) -o $@
$(B)/zl-trace-test: tests/zl-trace-test.c zl-trace.c $(LIB_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-trace-test.c $(LIB_SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-trace-test
	./$(B)/zl-trace-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-trace-test.c $(LIB_SRC) $(LDLIBS) -o $(B)/zl-trace-test-asan
	./$(B)/zl-trace-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
