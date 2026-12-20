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
TESTS = test-control test-events test-memory test-ram test-populate

.PHONY: all modules compile check check-prebuilt clean prepare bundle $(TESTS) verify-prebuilt
all: modules

# Firmware is an independent runtime input. A KO build needs only the DDK.
prepare: guest.dtb
	$(PYTHON) $(ROOT)/scripts/pack-firmware.py "$(GUEST_DIR)" guest.dtb input

guest.dtb: $(ROOT)/config/guest.dts
	dtc -I dts -O dtb -o $@ $<

compile:
	@test -s "$(KDIR)/Module.symvers" || { echo 'Missing host Module.symvers in KDIR' >&2; exit 1; }
	+$(BUILD) modules
modules: compile
verify-prebuilt:
	$(PYTHON) $(ROOT)/tools/check-ko.py "$(MODULE)" "$(KDIR)" $(addprefix --gki ,$(GKI_DIRS)) $(if $(KMI),--kmi $(KMI))

$(TESTS):
	@set -e; tmp=$$(mktemp -d); trap 'rm -f "$$tmp/test"; rmdir "$$tmp"' EXIT; \
		$(TEST_CC) -std=gnu11 -O2 -Wall -Wextra -Werror \
			$(ROOT)/tools/$(subst -,-ko-,$@).c -o "$$tmp/test"; \
		"$$tmp/test"

check: modules
	+$(MAKE) check-prebuilt
check-prebuilt: verify-prebuilt $(TESTS)
	$(PYTHON) $(ROOT)/tools/test-check-ko.py "$(MODULE)" "$(KDIR)"

bundle: modules prepare
	$(PYTHON) $(ROOT)/scripts/bundle-ko.py "$(MODULE)" input --output "$(BUNDLE_DIR)" --kmi "$(or $(KMI),$(shell cat $(KDIR)/include/config/kernel.release))" $(if $(VMM),--vmm "$(VMM)")

clean:
	$(BUILD) clean
