# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
LDLIBS += -lcrypt -lext2fs -lcom_err -Wl,--gc-sections -larchive -lsquashfs -lacl -lattr -llzma -llz4 -lzstd -lbz2 -lz -pthread
ifeq ($(SLIRP),1)
CFLAGS += -DHOSTED_SLIRP
LDLIBS += -lslirp -lglib-2.0 -lpcre2-8 -pthread -lm
endif
# A single compile step depends on the requested link mode and SLIRP setting.
.PHONY: all check hosted
all: hosted

ifneq ($(GRALLOC),)
POOL_FLAGS = -DHOSTED_GRALLOC='"$(abspath $(GRALLOC))"'
POOL_FLAGS += -DHOSTED_BROKER='"$(abspath $(dir $(GRALLOC)))/libhosted_broker.so"'
POOL_FLAGS += -DHOSTED_BROKER_DEX='"$(abspath $(dir $(GRALLOC)))/broker.dex"'
ifeq ($(SCANOUT_TEST),1)
POOL_FLAGS += -DHOSTED_SCANOUT_TEST
endif
POOL_SRC = pool.c gralloc.S
endif
MANAGER = image.c profile.c account.c rootfs.c hosted.c menu.c lifecycle.c console.c machine.c gpu.c gpu-ring.c display.c buffer.c net.c virtio.c
hosted: $(MANAGER) import.h navigation.h terminal.h profile.h image.h manager.h lifecycle.h machine.h gpu.h gpu-ring.h ../abi/hosted-gpu-ring.h display.h ../abi/hosted-display.h buffer.h ../abi/hosted-dmabuf.h ../abi/hosted-gpu.h ../abi/kgsl-native.h ../abi/kgsl-info.h net.h virtio.h ../abi/hosted-virtio.h ../abi/hosted-io.h ../abi/hosted-uapi.h
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror $(POOL_FLAGS) $(MANAGER) $(POOL_SRC) $(LDFLAGS) $(LDLIBS) -o $@ -lcrypto

check: hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-display.c display.c -Wl,--wrap=ioctl $(LDFLAGS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-buffer.c buffer.c -Wl,--wrap=fstatfs,--wrap=ioctl $(LDFLAGS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-gpu.c gpu-ring.c display.c -pthread $(LDFLAGS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -DHOSTED_GRALLOC test-gpu.c gpu-ring.c display.c -pthread $(LDFLAGS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-virtio.c net.c -Wl,--wrap=ioctl,--wrap=fdatasync,--wrap=fallocate $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror $(MANAGER) test-ioctl.c -Wl,--wrap=ioctl,--wrap=uname $(LDFLAGS) $(LDLIBS) -o "$$t" -lcrypto; \
		python3 test-manager.py "$$t"; \
		python3 test-menu.py "$$t" "$(SLIRP)"
	python3 test-console.py ./hosted
	python3 test-account.py
	TEST_VDRM=$(if $(GRALLOC),1,0) python3 test-navigation.py
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-machine.c image.c profile.c account.c rootfs.c machine.c gpu.c gpu-ring.c display.c buffer.c net.c virtio.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		python3 test-image.py "$$t"; \
		"$$t"
ifeq ($(SLIRP),1)
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-net.c net.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
endif
