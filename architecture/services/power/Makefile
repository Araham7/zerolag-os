# zl-powerd: PC (ya arm64 board) pe build aur test.
#   make        -> build/zl-powerd, build/zl-power, build/zl-power-test
#   make test   -> nakli sysfs ped pe policy; asli /sys wala hissa root + file ho tab
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude
B = build
all: $(B)/zl-powerd $(B)/zl-power $(B)/zl-power-test
$(B):
	mkdir -p $(B)
$(B)/zl-powerd: zl-powerd.c src/zl_powerd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-powerd.c src/zl_powerd.c -o $@
$(B)/zl-power: zl-power.c src/zl_powerd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-power.c src/zl_powerd.c -o $@
$(B)/zl-power-test: tests/zl-power-test.c src/zl_powerd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-power-test.c src/zl_powerd.c -o $@
test: $(B)/zl-power-test
	./$(B)/zl-power-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-power-test.c src/zl_powerd.c -o $(B)/zl-power-test-asan
	./$(B)/zl-power-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
