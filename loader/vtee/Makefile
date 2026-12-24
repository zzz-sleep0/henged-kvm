# SPDX-License-Identifier: GPL-2.0-only
KDIR ?= /lib/modules/$(shell uname -r)/build
LLVM ?= 1
MODPOST ?= $(if $(wildcard $(KDIR)/scripts/mod/modpost-checked),scripts/mod/modpost-checked,scripts/mod/modpost)
BTF_TOOL := $(wildcard $(abspath $(KDIR))/tools/bpf/resolve_btfids/resolve_btfids.native)
BUILD = $(MAKE) -C "$(abspath $(KDIR))" M="$(CURDIR)" ARCH=arm64 LLVM="$(LLVM)" MODPOST="$(MODPOST)" $(if $(BTF_TOOL),RESOLVE_BTFIDS="$(BTF_TOOL)")
GKI ?= $(KDIR)/source/android
KMI ?= $(notdir $(abspath $(KDIR)))
.PHONY: modules verify clean test
modules:
	@test -s "$(KDIR)/Module.symvers"
	+$(BUILD) modules
verify: modules
	python3 ../../tools/check-ko.py --vtee henged_vtee.ko "$(KDIR)" --kmi "$(KMI)" --gki "$(GKI)"
smoke: smoke.c api.h service.h service.c ../../tests/vtee/*.h ../../tests/vtee/vtee.c ../../tests/vtee/smp.c ../../tests/vtee/instances.c
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O2 -I../../tests/vtee smoke.c service.c state.c topology.c pool.c -o $@
test: smoke ram-test
	./smoke
	./ram-test
clean:
	+$(BUILD) clean
	$(RM) smoke control kvm-smoke ram-test

.PHONY: preflight
preflight: verify test kvm-smoke
	sha256sum henged_vtee.ko smoke kvm-smoke
	python3 preflight.py --kdir "$(KDIR)" --gki "$(GKI)"

control: control.c api.h ../../tests/vtee/vtee.h
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O2 -I../../tests/vtee control.c -o $@

kvm-smoke: kvm-smoke.c api.h ../../tests/vtee/vtee.h
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O2 -I../../tests/vtee $< -o $@

ram-test: ram.c ram.h ram-test.c
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O2 ram.c ram-test.c -o $@
