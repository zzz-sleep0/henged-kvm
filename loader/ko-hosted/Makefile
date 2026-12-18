# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= /lib/modules/$(shell uname -r)/build
LLVM ?= -18
GUEST_DIR ?=
GKI_DIRS ?= $(wildcard $(KDIR)/gki-abi/gki-*)
MODPOST ?= $(if $(wildcard $(KDIR)/scripts/mod/modpost-checked),scripts/mod/modpost-checked,scripts/mod/modpost)
PYTHON ?= python3
TEST_CC ?= $(if $(filter 1,$(LLVM)),clang,clang$(LLVM))
ROOT := $(abspath ../..)
MODULE := $(CURDIR)/hosted_guest.ko
BUILD := $(MAKE) -C "$(abspath $(KDIR))" M="$(CURDIR)" ARCH=arm64 LLVM="$(LLVM)" MODPOST="$(MODPOST)"
BUNDLE_DIR ?= $(ROOT)/bundle
PAIR = $(PYTHON) $(ROOT)/scripts/bundle-ko.py "$(MODULE)" "$(GUEST_DIR)" guest.dtb

.PHONY: all modules compile check check-prebuilt clean prepare bundle test-control test-events test-memory test-ram test-populate
all: modules

# The companion guest must already be built and pass the layout checks.
prepare: guest.dtb
	@test -n "$(GUEST_DIR)" || { echo 'Set GUEST_DIR to the patched Linux build directory' >&2; exit 1; }
	$(PYTHON) $(ROOT)/scripts/prepare-ko.py "$(GUEST_DIR)" guest.dtb guest-files.h

guest.dtb: $(ROOT)/config/guest.dts
	dtc -I dts -O dtb -o $@ $<

compile: prepare
	@test -s "$(KDIR)/Module.symvers" || { echo 'Missing host Module.symvers in KDIR' >&2; exit 1; }
	+$(BUILD) modules
modules: compile
.PHONY: verify-prebuilt
modules verify-prebuilt:
	$(PYTHON) $(ROOT)/tools/check-ko.py "$(MODULE)" "$(KDIR)" $(addprefix --gki ,$(GKI_DIRS)) $(if $(KMI),--kmi $(KMI))
	$(PAIR)

test-control test-events test-memory test-ram test-populate:
	@set -e; tmp=$$(mktemp -d); trap 'rm -f "$$tmp/test"; rmdir "$$tmp"' EXIT; \
		$(TEST_CC) -std=gnu11 -O2 -Wall -Wextra -Werror \
			$(ROOT)/tools/$(subst -,-ko-,$@).c -o "$$tmp/test"; \
		"$$tmp/test"

check: modules
check-prebuilt: verify-prebuilt
check check-prebuilt: test-control test-events test-memory test-ram test-populate
	$(PYTHON) $(ROOT)/scripts/test-hosted-dtb.py guest.dtb
	$(PYTHON) $(ROOT)/scripts/test-prepare-ko.py "$(GUEST_DIR)" guest.dtb
	$(PYTHON) $(ROOT)/tools/test-check-ko.py "$(MODULE)" "$(KDIR)"
	$(PYTHON) $(ROOT)/scripts/test-bundle-ko.py "$(MODULE)" "$(GUEST_DIR)" guest.dtb

bundle: check
	$(PAIR) --output "$(BUNDLE_DIR)" $(if $(KMI),--kmi $(KMI) --kdir "$(KDIR)") $(if $(VMM),--vmm "$(VMM)")

clean:
	$(BUILD) clean
