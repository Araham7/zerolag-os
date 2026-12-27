# zl-camd: build. Test ke liye V4L2 capture camera chahiye (QEMU: vivid, zl.test=camera).
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CAP  = ../cap
RING = ../../ring
CPPFLAGS += -Iinclude -I$(CAP)/include -I$(RING)/include -I$(RING)/proto
CAPSRC = $(CAP)/src/zl_cap.c $(RING)/proto/zl_ring_proto.c
B = build
all: $(B)/zl-camd $(B)/zl-cam $(B)/zl-cam-test
$(B):
	mkdir -p $(B)
$(B)/zl-camd: zl-camd.c src/zl_camd.c $(CAPSRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
$(B)/zl-cam: zl-cam.c src/libzl_cam.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
$(B)/zl-cam-test: tests/zl-cam-test.c src/libzl_cam.c $(CAPSRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
test: all
	./$(B)/zl-cam-test ./$(B)/zl-camd $(CAP)/build/zl-capd
clean:
	rm -rf $(B)
.PHONY: all test clean
