# SPDX-License-Identifier: GPL-2.0-only
CC ?= cc
CFLAGS ?= -O2
DRM_CFLAGS ?= $(shell pkg-config --cflags libdrm)
WARN := -std=gnu11 -Wall -Wextra -Werror
.PHONY: all clean check-wait-reuse
all: compute vector.spv draw session info dmabuf-test
check-wait-reuse:
	CC="$(CC)" CFLAGS="$(CFLAGS)" LDFLAGS="$(LDFLAGS)" ./check-wait-reuse.sh
compute: compute.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -lvulkan -o $@
vector.spv: vector.comp
	glslangValidator -V $< -o $@
	spirv-val $@
draw: draw.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -lEGL -lGLESv2 -o $@
dmabuf-test: dmabuf/guest.c dmabuf/pattern.h dmabuf/frames.h ../../abi/hosted-drm.h ../../abi/hosted-dmabuf.h ../../abi/kgsl-native.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(DRM_CFLAGS) $< $(LDFLAGS) -lEGL -lGLESv2 -lgbm -ldrm -o $@
session: session.c ../../abi/hosted-gpu.h ../../abi/kgsl-native.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
info: ../test-kgsl-info.c ../../abi/kgsl-info.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
clean:
	$(RM) compute vector.spv draw session info dmabuf-test
