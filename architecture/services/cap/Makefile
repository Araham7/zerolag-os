# zl-capd + libzl-cap: PC (ya arm64 board) pe build aur test.
#   make         -> build/zl-capd, build/zl-cap, build/libzl-cap.a, build/zl-cap-test
#   make test    -> tokens ka test (root chahiye: apps alag uid pe)
#   make asan    -> AddressSanitizer + UBSan ke saath test
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
CPPFLAGS += -Iinclude -I$(RING)/include -I$(RING)/proto
B = build
RING_SRC = $(RING)/src/zl_ring.c $(RING)/src/zl_ring_server.c $(RING)/src/zl_ring_client.c $(RING)/src/zl_ring_stream.c $(RING)/proto/zl_ring_proto.c

all: $(B)/zl-capd $(B)/zl-cap $(B)/libzl-cap.a $(B)/zl-cap-test
$(B):
	mkdir -p $(B)
$(B)/libzl-cap.a: src/zl_cap.c include/zl_cap.h | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c src/zl_cap.c -o $(B)/zl_cap.o
	$(AR) rcs $@ $(B)/zl_cap.o
$(B)/zl-capd: zl-capd.c src/zl_capd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-capd.c src/zl_capd.c $(RING)/proto/zl_ring_proto.c $(LDFLAGS) -o $@
$(B)/zl-cap: zl-cap.c $(B)/libzl-cap.a
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-cap.c $(B)/libzl-cap.a $(RING)/proto/zl_ring_proto.c $(LDFLAGS) -o $@
$(B)/zl-cap-test: tests/zl-cap-test.c src/zl_cap.c src/zl_capd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread tests/zl-cap-test.c src/zl_cap.c src/zl_capd.c $(RING_SRC) $(LDFLAGS) -o $@
test: $(B)/zl-cap-test
	./$(B)/zl-cap-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined -pthread tests/zl-cap-test.c src/zl_cap.c src/zl_capd.c $(RING_SRC) -o $(B)/zl-cap-test-asan
	./$(B)/zl-cap-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
