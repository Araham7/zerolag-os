# zl-sensord: PC (ya arm64 board) pe build aur test.
#   make         -> build/zl-sensord, build/zl-sensor-test
#   make test    -> fusion test (zl-hwd sim board ke jaane-pehchane ghumav se)
#   make asan    -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
CAP      = ../cap
HWD      = ../../hwd
LOG      = ../../sdk/zl-log
TRACE    = ../../tools/zl-trace
CPPFLAGS += -I../admit/include -I$(HWD)/include -I$(RING)/include -I$(RING)/proto -I$(CAP)/include -I$(LOG)/include -I$(TRACE)/include
LDLIBS   += -pthread -lm
B = build
RING_SRC = $(RING)/src/zl_ring.c $(RING)/src/zl_ring_server.c $(RING)/src/zl_ring_client.c $(RING)/src/zl_ring_stream.c $(RING)/proto/zl_ring_proto.c
SD_SRC   = src/zl_sensord.c $(LOG)/src/zl_log.c $(TRACE)/src/zl_trace.c $(HWD)/src/zl_hw.c $(HWD)/src/hwmap.c $(RING_SRC) ../admit/src/zl_admit.c
TEST_SRC = tests/zl-sensor-test.c $(SD_SRC) $(HWD)/src/zl_hwd.c $(CAP)/src/zl_cap.c

all: $(B)/zl-sensord $(B)/zl-sensor-test
$(B):
	mkdir -p $(B)
$(B)/zl-sensord: zl-sensord.c $(SD_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-sensord.c $(SD_SRC) $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-sensor-test: $(TEST_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(TEST_SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-sensor-test
	./$(B)/zl-sensor-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined $(TEST_SRC) $(LDLIBS) -o $(B)/zl-sensor-test-asan
	./$(B)/zl-sensor-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
