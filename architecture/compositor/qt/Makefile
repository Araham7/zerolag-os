# qzldisplay (Qt 6 QPA plugin) + zl-qt-demo, arm64 ke liye cross-compile.
# Qt khud repo mein nahi: fetch-qt-sysroot.sh Ubuntu 24.04 ke arm64 Qt 6 packages ek sysroot mein nikalta hai.
CROSS_COMPILE ?= aarch64-linux-gnu-
CXX     := $(CROSS_COMPILE)g++
CC      := $(CROSS_COMPILE)gcc
WORK    ?= $(HOME)/zl-work
SYSROOT ?= $(WORK)/qt-root
QTINC   := $(SYSROOT)/usr/include/aarch64-linux-gnu/qt6
QTVER   ?= 6.4.2
MOC     ?= /usr/lib/qt6/libexec/moc
PROTO   := ../protocol
CXXFLAGS ?= -O2 -std=c++17 -fPIC -Wall -Wextra
QTINCS  := -I$(QTINC) -I$(QTINC)/QtCore -I$(QTINC)/QtGui -I$(QTINC)/QtWidgets \
           -I$(QTINC)/QtCore/$(QTVER) -I$(QTINC)/QtCore/$(QTVER)/QtCore -I$(QTINC)/QtGui/$(QTVER) -I$(QTINC)/QtGui/$(QTVER)/QtGui \
           -I$(PROTO) -DQT_NO_DEBUG
QTFLAGS := --sysroot=$(SYSROOT) $(QTINCS)
LIBDIR  := $(SYSROOT)/usr/lib/aarch64-linux-gnu

all: libqzldisplay.so zl-qt-demo

qzldisplay.moc: qzldisplay.cpp
	$(MOC) $(QTINCS) $< -o $@

libzl-display.pic.o: $(PROTO)/libzl-display.c $(PROTO)/zl/display.h
	$(CC) --sysroot=$(SYSROOT) -O2 -fPIC -I$(PROTO) -c $< -o $@

libqzldisplay.so: qzldisplay.cpp qzldisplay.moc zldisplay.json libzl-display.pic.o
	$(CXX) $(CXXFLAGS) $(QTFLAGS) -I. -shared qzldisplay.cpp libzl-display.pic.o -o $@ \
	  -L$(LIBDIR) -Wl,-rpath-link,$(LIBDIR) -lQt6Gui -lQt6Core

zl-qt-demo: zl-qt-demo.cpp
	$(CXX) $(CXXFLAGS) $(QTFLAGS) $< -o $@ -L$(LIBDIR) -Wl,-rpath-link,$(LIBDIR) -lQt6Widgets -lQt6Gui -lQt6Core

clean:
	rm -f qzldisplay.moc libzl-display.pic.o libqzldisplay.so zl-qt-demo
.PHONY: all clean
