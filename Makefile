# SPDX-License-Identifier: GPL-2.0-only
KO := loader/ko-hosted
QEMU ?= qemu-system-aarch64
PYTHON ?= python3
VERSION ?= 0.0.$(shell date -u +%Y%m%d%H%M%S)

.PHONY: ko check check-unicorn check-kvm check-qemu check-lxc efi check-edk2 termux deploy-ko
ko:
	$(MAKE) -C $(KO) modules

# Portable tests never open a device. The live targets below require an
# already loaded module and never load, unload or replace one implicitly.
check:
	$(MAKE) -C $(KO) test-dbt test-firmware test-bus test-henge
	$(MAKE) -C tests/offline check
	$(PYTHON) termux/test-launcher.py
	$(PYTHON) tools/test-henge-profile.py
	$(PYTHON) tools/test-qemu-kvm.py --help >/dev/null
	$(PYTHON) scripts/fetch-lxc-alpine.py --help >/dev/null
	$(PYTHON) tools/test-lxc-alpine.py --help >/dev/null
.PHONY: check-native
check-native:
	$(MAKE) -C $(KO) A64_TEST=1 test-dbt test-firmware test-bus test-henge test-dbt-unicorn
check-unicorn:
	$(MAKE) -C $(KO) test-dbt-unicorn
check-kvm:
	$(MAKE) -C $(KO) test-kvm
efi check-edk2:
	$(MAKE) -C tests/offline $@
check-qemu: efi
	$(PYTHON) tools/test-qemu-kvm.py --qemu "$(QEMU)" $(if $(IMAGE),--image "$(IMAGE)") \
		$(if $(BIOS),--bios "$(BIOS)") $(if $(filter 1,$(EFI_DTB)),--efi-dtb) $(if $(ALPINE_INITRD),--busybox "$(IMAGE)" "$(ALPINE_INITRD)") \
		$(if $(LOGS),--logs "$(LOGS)")

check-lxc:
	$(PYTHON) tools/test-lxc-alpine.py "$(QCOW2)" --bios "$(BIOS)" --qemu "$(QEMU)" \
		--state "$(LOGS)" $(if $(ROUNDS),--rounds "$(ROUNDS)")

# Copy an existing module without following an installation link.
deploy-ko:
	@set -eu; dir="$$MACHINE"; src="$(KO)/henged_kvm.ko"; \
	test -n "$$dir" && test -d "$$dir" && test -s "$$src" || \
		{ echo "Need an existing MACHINE directory and built $$src" >&2; exit 1; }; \
	dst="$$dir/henged_kvm.ko"; \
	if test -L "$$dst" || test -d "$$dst"; then echo "Refusing $$dst" >&2; exit 1; fi; \
	tmp=$$(mktemp "$$dir/.deploy.XXXXXXXX"); trap 'rm -f -- "$$tmp"' EXIT; \
	cp "$$src" "$$tmp"; mv -fT -- "$$tmp" "$$dst"
termux:
	$(PYTHON) scripts/package-termux.py "$(KO61)" "$(KO66)" henged-kvm.deb --version "$(VERSION)"

HENGE_PATCH ?= ../qemu-acce-test/src/qemu-henge/patches/0001-henge-engine.patch
.PHONY: check-upstream
check-upstream:
	$(PYTHON) tests/upstream/check.py "$(HENGE_PATCH)"
