# SPDX-License-Identifier: GPL-2.0-only
.PHONY: hosted ko guest deploy-hosted deploy-ko deploy-guest
hosted:
	$(MAKE) -C vmm hosted
ko:
	$(MAKE) -C loader/ko-hosted modules
guest:
	@test -n "$(GUEST_DIR)" || { echo "Set GUEST_DIR to extracted guest-arm64-4k" >&2; exit 1; }
	$(MAKE) -C loader/ko-hosted prepare GUEST_DIR="$(abspath $(GUEST_DIR))"

# Deploy previously built files only. Never follow module installation links.
deploy-hosted: source = vmm/hosted
deploy-ko: source = loader/ko-hosted/hosted_guest.ko
deploy-guest: source = loader/ko-hosted/input
deploy-hosted deploy-ko deploy-guest:
	@set -eu; dir="$$MACHINE"; src="$(source)"; \
	test -n "$$dir" && test -d "$$dir" && test -s "$$src" || \
		{ echo "Need an existing MACHINE directory and built $$src" >&2; exit 1; }; \
	dst="$$dir/$${src##*/}"; \
	if test -L "$$dst" || test -d "$$dst"; then echo "Refusing $$dst" >&2; exit 1; fi; \
	tmp=$$(mktemp "$$dir/.deploy.XXXXXXXX"); trap 'rm -f -- "$$tmp"' EXIT; \
	cp "$$src" "$$tmp"; if test "$$src" = vmm/hosted; then chmod 700 "$$tmp"; fi; \
	mv -fT -- "$$tmp" "$$dst"

.PHONY: termux
VERSION ?= 0.0.$(shell date -u +%Y%m%d%H%M%S)
INPUT ?= loader/ko-hosted/input
termux:
	python3 scripts/package-termux.py vmm/hosted "$(INPUT)" "$(KO61)" "$(KO66)" hosted.deb --version "$(VERSION)"
