# zl-hwd + zl-hw: PC (ya arm64 board) pe build aur test.
#   make         -> build/zl-hwd, build/zl-hw, build/zl-hw-test
#   make test    -> /hw tree ka test (zl-capd ke saath, root nahi chahiye) + zl-gpio-test (gpio-sim
#                   wala hissa sirf test kernel pe, warna SKIP)
#   make asan    -> AddressSanitizer + UBSan ke saath test
#   make check   -> boards/sim/hwmap.toml jaancho
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../ring
CAP      = ../services/cap
TRACE    = ../tools/zl-trace
CPPFLAGS += -Iinclude -I$(RING)/include -I$(RING)/proto -I$(CAP)/include -I$(TRACE)/include
LDLIBS   += -pthread -lm
B = build
RING_SRC = $(RING)/src/zl_ring.c $(RING)/src/zl_ring_server.c $(RING)/src/zl_ring_client.c $(RING)/src/zl_ring_stream.c $(RING)/proto/zl_ring_proto.c
HW_SRC   = src/zl_hw.c src/hwmap.c src/gpiod.c
HWD_SRC  = src/zl_hwd.c $(TRACE)/src/zl_trace.c $(HW_SRC) $(CAP)/src/zl_cap.c $(RING_SRC)

all: $(B)/zl-hwd $(B)/zl-hw $(B)/zl-hw-test $(B)/zl-gpio-test
$(B):
	mkdir -p $(B)
$(B)/zl-hwd: zl-hwd.c $(HWD_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-hwd.c $(HWD_SRC) $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-hw: zl-hw.c $(HW_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-hw.c $(HW_SRC) $(TRACE)/src/zl_trace.c $(CAP)/src/zl_cap.c $(RING_SRC) $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-hw-test: tests/zl-hw-test.c $(HWD_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-hw-test.c $(HWD_SRC) $(CAP)/src/zl_capd.c $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-gpio-test: tests/zl-gpio-test.c $(HWD_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-gpio-test.c $(HWD_SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-hw-test $(B)/zl-gpio-test
	./$(B)/zl-hw-test
	./$(B)/zl-gpio-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-hw-test.c $(HWD_SRC) $(CAP)/src/zl_capd.c $(LDLIBS) -o $(B)/zl-hw-test-asan
	./$(B)/zl-hw-test-asan
check: $(B)/zl-hwd
	./$(B)/zl-hwd --check --map ../boards/sim/hwmap.toml
clean:
	rm -rf $(B)
.PHONY: all test asan check clean
