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
