Q ?= $(abspath ../../../arcade-incoming/emulator/vendor/qemu-9.1.2)
B ?= $(abspath ../../../arcade-incoming/emulator/build)
insncount.dylib: insncount.c
	cc -shared -fPIC -o $@ $< -I$(Q)/include/qemu $(shell pkg-config --cflags glib-2.0) -undefined dynamic_lookup $(shell pkg-config --libs glib-2.0)
