# SPDX-License-Identifier: GPL-2.0-only
CC ?= cc
CFLAGS ?= -O2
PYTHON ?= python3
DTC ?= dtc
LLVM_MC ?= llvm-mc
LD_LLD ?= ld.lld
CORE := ../../loader/ko-hosted
include $(CORE)/engine.mk
SOURCES := offline.c $(FIXTURE_SOURCES) $(addprefix $(CORE)/,$(ENGINE_SOURCES))
# AArch64 runs the same native spans exercised by check-native.
# Keep the portable executor for cross-host regression and comparison.
NATIVE_A64 ?= $(shell $(CC) -dumpmachine | grep -Eq '^(aarch64|arm64)' && echo 1 || echo 0)
ifeq ($(NATIVE_A64),1)
SOURCES += $(CORE)/henge/run-user.c
CPPFLAGS += -DHENGE_NATIVE_A64
endif
HEADERS := $(wildcard $(CORE)/dbt*.h $(CORE)/henge/*.h)
WARN := -std=gnu11 -Wall -Wextra -Werror

.PHONY: all check smoke clean
all: offline
.build:
	mkdir -p $@
.build/board.h: embed-board.py ../../config/dbt-board.dts ../../config/dbt-probe.dts ../../config/dbt-firmware.dts ../../config/dbt-disk.dts | .build
	$(PYTHON) $< $(DTC) >$@.tmp && mv $@.tmp $@
.build/backend-$(NATIVE_A64): | .build
	rm -f .build/backend-*
	touch $@
offline: .build/backend-$(NATIVE_A64) $(SOURCES) $(HEADERS) .build/board.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -I.build -I$(CORE) $(SOURCES) $(LDFLAGS) $(LDLIBS) -o $@
.build/init.o: ../init.S | .build
	$(LLVM_MC) -triple=aarch64 -filetype=obj $< -o $@
.build/init: .build/init.o
	$(LD_LLD) -m aarch64elf -static -z max-page-size=4096 -s $< -o $@
.build/init.cpio: .build/init ../../scripts/make-initramfs.py
	$(PYTHON) ../../scripts/make-initramfs.py $< $@
smoke: offline .build/init.cpio
check: smoke
	$(PYTHON) test-hosted.py ./offline $(NATIVE_A64)
clean:
	rm -rf .build offline

EFI_CC ?= clang
LLD_LINK ?= lld-link
.build/efi-boot.obj: ../efi-boot.c | .build
	$(EFI_CC) --target=aarch64-pc-windows-msvc $(WARN) -Os -ffreestanding -fno-stack-protector -mgeneral-regs-only -c $< -o $@
.build/BOOTAA64.EFI: .build/efi-boot.obj
	$(LLD_LINK) /machine:arm64 /subsystem:efi_application /nodefaultlib /entry:efi_main /timestamp:0 /out:$@ $<

.PHONY: efi check-edk2
efi: smoke .build/BOOTAA64.EFI
check-edk2: efi
	@test -n "$(BIOS)" || { echo 'Set BIOS to the directory containing both EDK2 banks' >&2; exit 1; }
	$(PYTHON) test-edk2.py "$(BIOS)"
	$(PYTHON) test-edk2.py "$(BIOS)" --disk-test
	$(if $(IMAGE),$(PYTHON) test-edk2.py "$(BIOS)" --image "$(IMAGE)")
