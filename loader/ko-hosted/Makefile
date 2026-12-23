# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= /lib/modules/$(shell uname -r)/build
LLVM ?= 1
MODPOST ?= $(if $(wildcard $(KDIR)/scripts/mod/modpost-checked),scripts/mod/modpost-checked,scripts/mod/modpost)
PYTHON ?= python3
TEST_CC ?= $(if $(filter 1,$(LLVM)),clang,clang$(LLVM))
ROOT := $(abspath ../..)
MODULE := $(CURDIR)/henged_kvm.ko
GKI_DIRS ?= $(wildcard $(KDIR)/gki-abi/gki-*)
BUILD := $(MAKE) -C "$(abspath $(KDIR))" M="$(CURDIR)" ARCH=arm64 LLVM="$(LLVM)" MODPOST="$(MODPOST)"
include engine.mk
CORE := $(ENGINE_SOURCES) $(addprefix $(ROOT)/tests/offline/,$(FIXTURE_SOURCES))
WARN := -std=gnu11 -O2 -Wall -Wextra -Werror
ifeq ($(A64_TEST),1)
CORE += henge/run-user.c
WARN += -DHENGE_NATIVE_A64 -DHENGE_A64_TEST
endif

.PHONY: all modules check check-prebuilt clean test-dbt test-firmware test-bus test-henge test-dbt-unicorn verify-prebuilt
all: modules
modules:
	@test -s "$(KDIR)/Module.symvers" || { echo 'Missing host Module.symvers in KDIR' >&2; exit 1; }
	+$(BUILD) modules
verify-prebuilt:
	$(PYTHON) $(ROOT)/tools/check-ko.py "$(MODULE)" "$(KDIR)" $(addprefix --gki ,$(GKI_DIRS)) $(if $(KMI),--kmi $(KMI))

test-dbt test-firmware test-bus test-henge test-dbt-unicorn:
	@set -e; tmp=$$(mktemp -d); trap 'rm -f "$$tmp/test"; rmdir "$$tmp"' EXIT; \
		$(TEST_CC) $(WARN) -I. $(TEST_FLAGS) $(ROOT)/tools/$(patsubst test-%,test-ko-%,$@).c \
		$(CORE) $(if $(filter test-dbt-unicorn,$@),-lunicorn) -o "$$tmp/test"; \
		"$$tmp/test"
.PHONY: test-kvm
test-kvm:
	@set -e; tmp=$$(mktemp -d); trap 'rm -f "$$tmp/test"; rmdir "$$tmp"' EXIT; \
		$(TEST_CC) $(WARN) $(TEST_FLAGS) $(ROOT)/tools/test-ko-kvm.c -pthread -o "$$tmp/test"; \
		"$$tmp/test"
check: modules
	+$(MAKE) check-prebuilt
check-prebuilt: verify-prebuilt test-dbt test-firmware test-bus test-henge
	$(PYTHON) $(ROOT)/tools/test-check-ko.py "$(MODULE)" "$(KDIR)"
clean:
	$(BUILD) clean

.PHONY: build-compare
build-compare:
	@test -n "$(OUT)"
	$(TEST_CC) $(WARN) -I. $(TEST_FLAGS) $(ROOT)/tests/upstream/compare.c $(CORE) -o "$(OUT)"
