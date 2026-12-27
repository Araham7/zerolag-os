# libzl-display (static) + zl-display-demo app. Static arm64 binary QEMU initramfs ke liye.
CROSS_COMPILE ?= aarch64-linux-gnu-
CC     := $(CROSS_COMPILE)gcc
AR     := $(CROSS_COMPILE)ar
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c11 -I.
LDFLAGS ?= -static

all: libzl-display.a zl-display-demo

libzl-display.a: libzl-display.c zl/display.h display-protocol.h
	$(CC) $(CFLAGS) -c libzl-display.c -o libzl-display.o
	$(AR) rcs $@ libzl-display.o

zl-display-demo: zl-display-demo.c libzl-display.a
	$(CC) $(CFLAGS) zl-display-demo.c libzl-display.a -o $@ $(LDFLAGS)

clean:
	rm -f libzl-display.o libzl-display.a zl-display-demo
.PHONY: all clean
