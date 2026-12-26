# SPDX-License-Identifier: GPL-2.0
ifneq ($(KERNELRELEASE),)
obj-m += el1kvm.o
# Keep the historical EL1 experiment separate from the user-memory backend.
ifeq ($(EL1KVM_LEGACY),1)
el1kvm-y := legacy/main.o vec.o kr/core.o kr/access.o kr/discover.o kr/symbol.o kr/slide.o kr/fastboot.o kr/hint.o kr/variant.o kr/anchor.o
ccflags-y += -I$(src)/kr -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes -std=gnu11
else
el1kvm-y := main.o uapi.o run.o traps.o transfer.o memory.o dirty.o events.o timer.o stats.o exceptions.o
EL1KVM_BACKEND ?= el1
ifeq ($(EL1KVM_BACKEND),el1)
ccflags-y += -DSH_EL1
ifeq ($(EL1KVM_TIMING),1)
ccflags-y += -DSH_TIMING
asflags-y += -DSH_TIMING
endif
el1kvm-y += el1.o shadow.o entry.o
# Android GKI can trim exports which the DDK still advertises.
ifeq ($(CONFIG_ANDROID_VENDOR_HOOKS),y)
ccflags-y += -DSH_GKI
el1kvm-y += gki.o kr/core.o kr/access.o kr/discover.o kr/symbol.o kr/slide.o kr/hint.o kr/anchor.o
endif
else ifeq ($(EL1KVM_BACKEND),reference)
el1kvm-y += reference.o integer.o simd.o
else
$(error Unknown EL1KVM_BACKEND $(EL1KVM_BACKEND))
endif
endif
else
.PHONY: check check-kernel check-qemu check-uefi check-linux check-linux-uefi check-device check-device-linux check-device-smp check-device-functional check-device-distro check-device-ubuntu check-all
check:
	python3 tests/check.py
check-kernel:
	python3 tests/check.py --kernel
check-qemu:
	python3 tests/check.py --qemu-run
check-uefi:
	python3 tests/check_uefi.py
check-device-smp:
	python3 -u tests/check_smp.py $(DEVICE_ARGS)
check-device-functional:
	python3 -u tests/check_device.py --module el1kvm.ko --functional $(DEVICE_ARGS)
check-device:
	python3 -u tests/check_device.py --module el1kvm.ko $(DEVICE_ARGS)
SH_EFI_OUT ?= $(CURDIR)/.efi-build
check-device-linux:
	python3 -u tests/check_device.py --module el1kvm.ko --linux-out "$(SH_EFI_OUT)" $(DEVICE_ARGS)
DISTRO_IMAGE ?= ../artifacts/images/debian-trixie-arm64-default-20261225.qcow2
DISTRO_OUT ?= $(CURDIR)/.distro-$(shell date +%Y%m%d-%H%M%S)
check-device-distro:
	python3 -u tests/check_distro.py "$(DISTRO_IMAGE)" --out "$(DISTRO_OUT)" $(DEVICE_ARGS)
UBUNTU_OUT ?= $(CURDIR)/.ubuntu-$(shell date +%Y%m%d-%H%M%S)
check-device-ubuntu:
	python3 -u tests/check_ubuntu.py --out "$(UBUNTU_OUT)" $(DEVICE_ARGS)
check-linux:
	python3 tests/check_linux.py
check-linux-uefi:
	python3 tests/check_linux.py --case uefi
check-all:
	python3 tests/check.py --sanitize --kernel --legacy --qemu-run
endif
