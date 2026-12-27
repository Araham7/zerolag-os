# zl-netd: PC (ya arm64 board) pe build aur test.
#   make        -> build/zl-netd, build/zl-net, build/zl-net-test
#   make test   -> veth jodi + test ka apna DHCP server, alag network namespace mein (root chahiye);
#                  zl-wifi-test nakli WiFi radios (mac80211_hwsim) pe, PC pe na hon to SKIP;
#                  zl-wpa-test: WPA2 crypto ke test vectors aur 4-way handshake (bina radio)
#   make asan   -> AddressSanitizer + UBSan
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude
B = build
NET_SRC = src/zl_netd.c src/nl.c src/nl80211.c src/dhcp.c src/client.c src/wpa.c src/wpa_crypto.c

all: $(B)/zl-netd $(B)/zl-net $(B)/zl-net-test $(B)/zl-wifi-test $(B)/zl-wpa-test $(B)/zl-btd $(B)/zl-bt $(B)/zl-bt-test
$(B):
	mkdir -p $(B)
$(B)/zl-netd: zl-netd.c $(NET_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-netd.c $(NET_SRC) $(LDFLAGS) -o $@
$(B)/zl-net: zl-net.c src/client.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-net.c src/client.c $(LDFLAGS) -o $@
$(B)/zl-net-test: tests/zl-net-test.c $(NET_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-net-test.c $(NET_SRC) $(LDFLAGS) -o $@
$(B)/zl-wifi-test: tests/zl-wifi-test.c $(NET_SRC) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-wifi-test.c $(NET_SRC) $(LDFLAGS) -o $@
$(B)/zl-wpa-test: tests/zl-wpa-test.c src/wpa.c src/wpa_crypto.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-wpa-test.c src/wpa.c src/wpa_crypto.c $(LDFLAGS) -o $@
$(B)/zl-btd: zl-btd.c src/zl_btd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-btd.c src/zl_btd.c $(LDFLAGS) -o $@
$(B)/zl-bt: zl-bt.c src/zl_btd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) zl-bt.c src/zl_btd.c $(LDFLAGS) -o $@
$(B)/zl-bt-test: tests/zl-bt-test.c src/zl_btd.c | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/zl-bt-test.c src/zl_btd.c $(LDFLAGS) -pthread -o $@
test: $(B)/zl-net-test $(B)/zl-wifi-test $(B)/zl-wpa-test $(B)/zl-bt-test
	./$(B)/zl-wpa-test
	./$(B)/zl-net-test
	./$(B)/zl-wifi-test
	./$(B)/zl-bt-test
asan: | $(B)
	$(CC) $(CPPFLAGS) -std=gnu11 -O1 -g -fsanitize=address,undefined tests/zl-net-test.c $(NET_SRC) -o $(B)/zl-net-test-asan
	./$(B)/zl-net-test-asan
clean:
	rm -rf $(B)
.PHONY: all test asan clean
