# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
LDLIBS += -lcrypt -lext2fs -lcom_err -Wl,--gc-sections -larchive -lsquashfs -lacl -lattr -llzma -llz4 -lzstd -lbz2 -lz -pthread
LDFLAGS ?= -static
LDLIBS += -lslirp -lglib-2.0 -lpcre2-8 -lm
WARN = -std=gnu11 -Wall -Wextra -Werror
MANAGER = image.c profile.c account.c rootfs.c hosted.c menu.c lifecycle.c console.c machine.c foreground.c util-hint.c gpu.c gpu-ring.c display.c buffer.c net.c virtio.c pool.c
OBJECTS = $(MANAGER:%.c=.build/%.o) .build/gralloc.o
ASSETS = .build/android/gralloc .build/android/broker.dex .build/android/libhosted_broker.so

.PHONY: all check clean FORCE
all: hosted

# One executable. Android objects are private link inputs. Changing a menu
# or device option does not require an SDK rebuild.
.build/android/gralloc: android/gralloc.c ../abi/hosted-pool.h
.build/android/broker.dex: android/Broker.java
.build/android/libhosted_broker.so: android/broker.c android/surface.c android/surface.h ../abi/hosted-display.h ../abi/hosted-gpu.h
$(ASSETS): android/build.sh
	android/build.sh "$(CURDIR)/.build/android" "$(@F)"

.build/flags: FORCE
	@mkdir -p .build
	@printf '%s\n' '$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) $(LDLIBS)' | cmp -s - $@ || \
		printf '%s\n' '$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) $(LDLIBS)' >$@

.build/gralloc.o: gralloc.S $(ASSETS) .build/flags
	$(CC) $(CPPFLAGS) -c $< -o $@

.build/%.o: %.c .build/flags
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)
hosted: $(OBJECTS)
	$(CC) $(CFLAGS) $(OBJECTS) $(LDFLAGS) $(LDLIBS) -o $@ -lcrypto

clean:
	rm -rf .build hosted

check: hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-foreground.c $(LDFLAGS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-display.c display.c -Wl,--wrap=ioctl,--wrap=clock_gettime $(LDFLAGS) -lz -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-buffer.c buffer.c -Wl,--wrap=fstatfs,--wrap=ioctl $(LDFLAGS) -lz -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-gpu.c gpu-ring.c display.c -pthread $(LDFLAGS) -lz -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-virtio.c net.c -Wl,--wrap=ioctl,--wrap=fdatasync,--wrap=fallocate $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(OBJECTS) test-ioctl.c -Wl,--wrap=ioctl,--wrap=uname $(LDFLAGS) $(LDLIBS) -o "$$t" -lcrypto; \
		python3 test-manager.py "$$t"; \
		python3 test-menu.py "$$t"
	python3 test-console.py ./hosted
	python3 test-account.py
	python3 test-navigation.py
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-machine.c $(filter-out .build/hosted.o .build/menu.o .build/lifecycle.o .build/console.o .build/gralloc.o .build/pool.o,$(OBJECTS)) $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		python3 test-image.py "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test-net.c net.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
