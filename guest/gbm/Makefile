# SPDX-License-Identifier: GPL-2.0-only
CFLAGS ?= -O2
DRM_CFLAGS ?= $(shell pkg-config --cflags libdrm gbm)

.PHONY: all clean
all: hosted_gbm.so

hosted_gbm.so: hosted.c ../../abi/hosted-drm.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRM_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-fPIC -shared -Wl,-z,defs,-z,relro,-z,now $< $(LDFLAGS) -ldrm -ldl -pthread -o $@

clean:
	$(RM) hosted_gbm.so

.PHONY: check
check: hosted_gbm.so
	@set -e; t=$$(mktemp -d); trap 'rm -rf "$$t"' EXIT; \
		cp hosted_gbm.so "$$t/"; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(DRM_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
			-DTEST_DRI -fPIC -shared test.c -o "$$t/dri_gbm.so"; \
		$(CC) $(CPPFLAGS) $(CFLAGS) $(DRM_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
			-Wl,-E test.c $(LDFLAGS) -lgbm -o "$$t/test"; \
		unset GBM_BACKEND; GBM_BACKENDS_PATH="$$t" "$$t/test"
