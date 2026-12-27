# zl-compositor: static arm64 binary (QEMU initramfs aur phone dono ke liye).
# Laptop pe:  make            (cross)   |   make CROSS_COMPILE=   (host pe check)
CROSS_COMPILE ?= aarch64-linux-gnu-
CC     := $(CROSS_COMPILE)gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c11
LDFLAGS ?= -static

zl-compositor: zl-compositor.c kms.c kms.h input.c input.h frame-scheduler.c frame-scheduler.h display-server.c display-server.h ../protocol/display-protocol.h
	$(CC) $(CFLAGS) zl-compositor.c kms.c input.c frame-scheduler.c display-server.c -o $@ $(LDFLAGS)

clean:
	rm -f zl-compositor
.PHONY: clean
