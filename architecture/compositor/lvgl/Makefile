# zl-lvgl: LVGL ko zl-display pe chalane wala app (static arm64).
# Pehle:  ./fetch-lvgl.sh   (LVGL source $HOME/zl-work/src/lvgl-<ver> mein aata hai)
CROSS_COMPILE ?= aarch64-linux-gnu-
CC       := $(CROSS_COMPILE)gcc
AR       := $(CROSS_COMPILE)ar
WORK     ?= $(HOME)/zl-work
LVGL_VER ?= 9.6.1
LVGL_DIR ?= $(WORK)/src/lvgl-$(LVGL_VER)
BUILD    ?= $(WORK)/bld-lvgl
PROTO    := ../protocol
CFLAGS   ?= -O2 -std=gnu11
CFLAGS   += -DLV_CONF_INCLUDE_SIMPLE -I. -I$(LVGL_DIR) -I$(PROTO)
LDFLAGS  ?= -static

LVGL_SRC := $(shell find $(LVGL_DIR)/src -name '*.c' 2>/dev/null)
LVGL_OBJ := $(patsubst $(LVGL_DIR)/%.c,$(BUILD)/%.o,$(LVGL_SRC))

all: zl-lvgl

$(BUILD)/%.o: $(LVGL_DIR)/%.c lv_conf.h
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/liblvgl.a: $(LVGL_OBJ)
	$(AR) rcs $@ $^

$(PROTO)/libzl-display.a:
	$(MAKE) -C $(PROTO) CROSS_COMPILE=$(CROSS_COMPILE) libzl-display.a

zl-lvgl: zl-lvgl.c lv_conf.h $(BUILD)/liblvgl.a $(PROTO)/libzl-display.a
	$(CC) $(CFLAGS) -Wall -Wextra -Werror zl-lvgl.c $(BUILD)/liblvgl.a $(PROTO)/libzl-display.a -lm -o $@ $(LDFLAGS)

clean:
	rm -rf zl-lvgl $(BUILD)
.PHONY: all clean
