# libzl-ui (static) + zl-ui-demo. libzl-display (../protocol) ke upar.
CROSS_COMPILE ?= aarch64-linux-gnu-
CC     := $(CROSS_COMPILE)gcc
AR     := $(CROSS_COMPILE)ar
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c11 -I. -I../protocol
LDFLAGS ?= -static
PROTO  := ../protocol

all: libzl-ui.a zl-ui-demo

$(PROTO)/libzl-display.a:
	$(MAKE) -C $(PROTO) CROSS_COMPILE=$(CROSS_COMPILE) libzl-display.a

libzl-ui.a: libzl-ui.c zl/ui.h font-text.h font-title.h
	$(CC) $(CFLAGS) -c libzl-ui.c -o libzl-ui.o
	$(AR) rcs $@ libzl-ui.o

zl-ui-demo: zl-ui-demo.c libzl-ui.a $(PROTO)/libzl-display.a
	$(CC) $(CFLAGS) zl-ui-demo.c libzl-ui.a $(PROTO)/libzl-display.a -o $@ $(LDFLAGS)

# Font dobara banana ho (DejaVu Sans Mono chahiye):
fonts:
	python3 -I make-font.py /usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf 18 text > font-text.h
	python3 -I make-font.py /usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf 30 title > font-title.h

clean:
	rm -f libzl-ui.o libzl-ui.a zl-ui-demo
.PHONY: all clean fonts
