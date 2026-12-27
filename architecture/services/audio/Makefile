# zl-audiod: PC (ya arm64 board) pe build aur test.
#   make         -> build/zl-audiod, build/zl-play, build/libzl-audio.a, build/zl-audio-test
#   make test    -> mic -> speaker test (zl-capd + zl-hwd sim mic ke saath)
#   make asan    -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
RING     = ../../ring
CAP      = ../cap
HWD      = ../../hwd
LOG      = ../../sdk/zl-log
TRACE    = ../../tools/zl-trace
CPPFLAGS += -I../admit/include -Iinclude -I$(HWD)/include -I$(RING)/include -I$(RING)/proto -I$(CAP)/include -I$(LOG)/include -I$(TRACE)/include
LDLIBS   += -pthread -lm
B = build
RING_SRC = $(RING)/src/zl_ring.c $(RING)/src/zl_ring_server.c $(RING)/src/zl_ring_client.c $(RING)/src/zl_ring_stream.c $(RING)/proto/zl_ring_proto.c
AUD_SRC  = src/zl_audiod.c ../admit/src/zl_admit.c $(LOG)/src/zl_log.c $(TRACE)/src/zl_trace.c $(HWD)/src/zl_hw.c $(HWD)/src/hwmap.c $(CAP)/src/zl_cap.c $(RING_SRC)
LIB_SRC  = src/zl_audio.c $(HWD)/src/zl_hw.c $(RING)/src/zl_ring.c
TEST_SRC = tests/zl-audio-test.c src/zl_audio.c ../admit/src/zl_admitd.c $(AUD_SRC) $(HWD)/src/zl_hwd.c $(CAP)/src/zl_capd.c

all: $(B)/zl-audiod $(B)/zl-play $(B)/libzl-audio.a $(B)/zl-audio-test
$(B):
	mkdir -p $(B)
$(B)/zl-audiod: zl-audiod.c $(AUD_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-audiod.c $(AUD_SRC) $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-play: zl-play.c $(LIB_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-play.c $(LIB_SRC) $(TRACE)/src/zl_trace.c $(LDFLAGS) $(LDLIBS) -o $@   # ZL_TRACE_DIR pe app ka ring bhi trace
$(B)/libzl-audio.a: $(LIB_SRC) | $(B)
	cd $(B) && $(CC) $(addprefix -I../,$(subst -I,,$(CPPFLAGS))) $(CFLAGS) -c $(addprefix ../,$(LIB_SRC))
	ar rcs $@ $(B)/zl_audio.o $(B)/zl_hw.o $(B)/zl_ring.o
$(B)/zl-audio-test: $(TEST_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(TEST_SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-audio-test
	./$(B)/zl-audio-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined $(TEST_SRC) $(LDLIBS) -o $(B)/zl-audio-test-asan
	./$(B)/zl-audio-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
