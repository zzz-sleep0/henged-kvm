# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= $(CURDIR)/ddk/opt/ddk/kdir/android14-6.1
export KDIR

.PHONY: check check-kernel modules
check check-kernel:
	$(MAKE) -C el1kvm $@

modules:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)/el1kvm" ARCH=arm64 LLVM=1 CONFIG_DEBUG_INFO_BTF_MODULES= modules
