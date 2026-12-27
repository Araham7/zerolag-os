# zl-ctl: zl-init ka CLI + "zl-ctl latency".
#   make         -> build/zl-ctl
#   make test    -> tests/latency-test.sh: saare daemons (zl-capd, zl-hwd, zl-sensord, zl-audiod, zl-admitd) saath chala ke
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
HWD      = ../../hwd
CPPFLAGS += -I$(HWD)/include -I$(RING)/include -I$(RING)/proto
LDLIBS   += -pthread -lm
B = build
RING_SRC = $(RING)/src/zl_ring.c $(RING)/src/zl_ring_server.c $(RING)/src/zl_ring_client.c $(RING)/src/zl_ring_stream.c $(RING)/proto/zl_ring_proto.c
SRC = zl-ctl.c latency.c $(HWD)/src/zl_hw.c $(RING_SRC)

all: $(B)/zl-ctl
$(B):
	mkdir -p $(B)
$(B)/zl-ctl: $(SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-ctl
	sh tests/latency-test.sh
clean:
	rm -rf $(B)
.PHONY: all test clean
