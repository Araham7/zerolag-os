# zl-admitd + libzl-admit + zl-admit CLI: PC (ya arm64 board) pe build aur test.
#   make         -> build/zl-admitd, build/zl-admit, build/zl-admit-test
#   make test    -> hisaab ke tests (kernel ko chhue bina)
#   make asan    -> AddressSanitizer + UBSan
# Kernel pe lagane ka test (cgroup partitions chahiye): zl-admit-test apply 2-3 (QEMU: ZL_TEST=admit)
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
HWD      = ../../hwd
CPPFLAGS += -Iinclude -I$(HWD)/include
LDLIBS   += -lm
B = build
SRC = src/zl_admitd.c src/zl_admit.c $(HWD)/src/hwmap.c $(HWD)/src/zl_hw.c

all: $(B)/zl-admitd $(B)/zl-admit $(B)/zl-admit-test
$(B):
	mkdir -p $(B)
$(B)/zl-admitd: zl-admitd.c $(SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-admitd.c $(SRC) $(LDFLAGS) $(LDLIBS) -o $@
$(B)/zl-admit: zl-admit.c src/zl_admit.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-admit.c src/zl_admit.c $(LDFLAGS) -o $@
$(B)/zl-admit-test: tests/zl-admit-test.c $(SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-admit-test.c $(SRC) $(LDFLAGS) $(LDLIBS) -o $@
test: $(B)/zl-admit-test
	./$(B)/zl-admit-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-admit-test.c $(SRC) $(LDLIBS) -o $(B)/zl-admit-test-asan
	./$(B)/zl-admit-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
