# zl-flutter (Flutter embedder) arm64 ke liye. Engine aur SDK repo mein nahi: fetch-flutter.sh laata hai.
CROSS_COMPILE ?= aarch64-linux-gnu-
CC      := $(CROSS_COMPILE)gcc
WORK    ?= $(HOME)/zl-work
SYSROOT ?= $(WORK)/qt-root
ENGINE  ?= $(WORK)/flengine/embedder
PROTO   := ../protocol
CFLAGS  ?= -O2 -Wall -Wextra -Werror

zl-flutter: zl-flutter.c $(PROTO)/libzl-display.c $(PROTO)/zl/display.h
	$(CC) --sysroot=$(SYSROOT) $(CFLAGS) -I$(ENGINE) -I$(PROTO) zl-flutter.c $(PROTO)/libzl-display.c -o $@ \
	  -L$(ENGINE) -lflutter_engine -lpthread -Wl,-rpath,/opt/zl/flutter

clean:
	rm -f zl-flutter
.PHONY: clean
