# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= /lib/modules/$(shell uname -r)/build
LLVM ?= -18

all:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH=arm64 LLVM="$(LLVM)" modules

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH=arm64 LLVM="$(LLVM)" clean

.PHONY: all clean
