# zl-netd: PC (ya arm64 board) pe build aur test.
#   make        -> build/zl-netd, build/zl-net, build/zl-net-test
#   make test   -> veth jodi + test ka apna DHCP server, alag network namespace mein (root chahiye)
#   make asan   -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude
B = build
NET_SRC = src/zl_netd.c src/nl.c src/dhcp.c src/client.c

all: $(B)/zl-netd $(B)/zl-net $(B)/zl-net-test
$(B):
	mkdir -p $(B)
$(B)/zl-netd: zl-netd.c $(NET_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-netd.c $(NET_SRC) $(LDFLAGS) -o $@
$(B)/zl-net: zl-net.c src/client.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-net.c src/client.c $(LDFLAGS) -o $@
$(B)/zl-net-test: tests/zl-net-test.c $(NET_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-net-test.c $(NET_SRC) $(LDFLAGS) -o $@
test: $(B)/zl-net-test
	./$(B)/zl-net-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-net-test.c $(NET_SRC) -o $(B)/zl-net-test-asan
	./$(B)/zl-net-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
