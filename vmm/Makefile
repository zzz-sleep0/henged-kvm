# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
ifeq ($(SLIRP),1)
CFLAGS += -DHOSTED_SLIRP
LDLIBS += -lslirp -lglib-2.0 -lpcre2-8 -pthread -lm
endif
.PHONY: all check
all: hosted

hosted: hosted.c console.c machine.c machine.h net.c net.h ../abi/hosted-io.h ../abi/hosted-uapi.h
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror hosted.c console.c machine.c net.c $(LDFLAGS) $(LDLIBS) -o $@

check: hosted
	python3 test-manager.py ./hosted
	python3 test-console.py ./hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-machine.c machine.c net.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
ifeq ($(SLIRP),1)
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-net.c net.c $(LDFLAGS) $(LDLIBS) -o "$$t"; \
		"$$t"
endif
