# SPDX-License-Identifier: GPL-2.0-only
CC ?= cc
CFLAGS ?= -O2
WARN := -std=gnu11 -Wall -Wextra -Werror
.PHONY: all clean
all: compute vector.spv draw session info
compute: compute.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -lvulkan -o $@
vector.spv: vector.comp
	glslangValidator -V $< -o $@
	spirv-val $@
draw: draw.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -lEGL -lGLESv2 -o $@
session: session.c ../../abi/hosted-gpu.h ../../abi/kgsl-native.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
info: ../test-kgsl-info.c ../../abi/kgsl-info.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
clean:
	$(RM) compute vector.spv draw session info
