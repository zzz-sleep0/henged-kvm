# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
.PHONY: all check
all: hosted

hosted: hosted.c console.c machine.c machine.h ../abi/hosted-io.h ../abi/hosted-uapi.h
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror hosted.c console.c machine.c $(LDFLAGS) -o $@

check: hosted
	python3 test-manager.py ./hosted
	python3 test-console.py ./hosted
	@set -e; t=$$(mktemp); trap 'rm -f "$$t"' EXIT; \
		$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror test-machine.c machine.c $(LDFLAGS) -o "$$t"; \
		"$$t"
