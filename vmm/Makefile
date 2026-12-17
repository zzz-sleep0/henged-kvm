# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
ifeq ($(SLIRP),1)
CFLAGS += -DHOSTED_SLIRP
LDLIBS += -lslirp -lglib-2.0 -lpcre2-8 -pthread -lm
endif
.PHONY: all check
all: hosted

hosted: lifecycle.h hosted.c lifecycle.c console.c machine.c machine.h net.c net.h virtio.c virtio.h ../abi/hosted-virtio.h ../abi/hosted-io.h ../abi/hosted-uapi.h
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror hosted.c lifecycle.c console.c machine.c net.c virtio.c $(LDFLAGS) $(LDLIBS) -o $@ -lcrypto

check: hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-virtio.c net.c -Wl,--wrap=ioctl,--wrap=fdatasync $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror hosted.c lifecycle.c console.c machine.c net.c virtio.c test-ioctl.c -Wl,--wrap=ioctl $(LDFLAGS) $(LDLIBS) -o "$$t" -lcrypto; \
		python3 test-manager.py "$$t"
	python3 test-console.py ./hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-machine.c machine.c net.c virtio.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
ifeq ($(SLIRP),1)
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-net.c net.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
endif
