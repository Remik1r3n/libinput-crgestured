CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

LIBEVDEV_CFLAGS := $(shell pkg-config --cflags libevdev)
LIBEVDEV_LIBS := $(shell pkg-config --libs libevdev)
LIBINPUT_CFLAGS := $(shell pkg-config --cflags libinput)
LIBINPUT_LIBS := $(shell pkg-config --libs libinput)

# Optional: override LIBINPUT_LIBDIR=/path/to/build to test an uninstalled libinput build
ifdef LIBINPUT_LIBDIR
LIBINPUT_RPATH := -Wl,-rpath,$(LIBINPUT_LIBDIR) -L$(LIBINPUT_LIBDIR)
else
LIBINPUT_RPATH :=
endif

.PHONY: all test clean

all: libreplay_shim.so replay_harness

libreplay_shim.so: replay_shim.c replay_ctrl.h
	$(CC) $(CFLAGS) -shared -fPIC -o $@ replay_shim.c $(LIBEVDEV_CFLAGS) $(LIBEVDEV_LIBS) -ldl

replay_harness: replay_harness.c replay_ctrl.h libreplay_shim.so
	$(CC) $(CFLAGS) -o $@ replay_harness.c -L. -lreplay_shim -Wl,-rpath,'$$ORIGIN' \
		$(LIBINPUT_CFLAGS) $(LIBINPUT_RPATH) $(LIBINPUT_LIBS) -lm

test: all
	./run_tests.sh

clean:
	rm -f libreplay_shim.so replay_harness
