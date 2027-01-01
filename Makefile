CXX     ?= c++
CXXFLAGS += -O2 -Wall -fPIC -shared
PKGFLAGS := $(shell pkg-config --cflags gtk+-3.0 vte-2.91)
PKGLIBS  := $(shell pkg-config --libs gtk+-3.0 vte-2.91)

all: 9notepad-native.so

9notepad-native.so: 9notepad-native.cpp terminal9-native-plugin.h
	$(CXX) $(CXXFLAGS) $(PKGFLAGS) -o $@ $< $(PKGLIBS)

check: 9notepad-native.so
	nm -D 9notepad-native.so | grep terminal9_native_plugin_init_v1

install: 9notepad-native.so
	@echo "Install with:  plugin $(CURDIR)/9notepad.bash   (from a Terminal9 pane)"

deb: 9notepad-native.so
	./build-deb.sh

clean:
	rm -f 9notepad-native.so

.PHONY: all check install deb clean
