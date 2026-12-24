# SPDX-License-Identifier: GPL-2.0-only
.PHONY: check
check: check-flow
	@set -eu; bin=$$(mktemp ./vtee-check.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG -pthread vtee.c test.c -o "$$bin"; \
	"$$bin"

NM ?= llvm-nm
SIZE ?= llvm-size
.PHONY: check-core
check-core:
	@set -eu; obj=$$(mktemp ./vtee-core.XXXXXX); trap 'rm -f "$$obj"' EXIT; \
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -ffreestanding -c vtee.c -o "$$obj"; \
	refs=$$($(NM) -u "$$obj"); \
	if test -n "$$refs"; then echo "$$refs" >&2; exit 1; fi; \
	$(SIZE) "$$obj"

.PHONY: check-flow
check-flow:
	@set -eu; bin=$$(mktemp ./vtee-flow.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c flow.c -o "$$bin"; \
	"$$bin"

.PHONY: check-io
check: check-io
check-io:
	@set -eu; bin=$$(mktemp ./vtee-io.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG -pthread vtee.c smp.c instances.c io.c -o "$$bin"; \
	"$$bin"
.PHONY: check-qmp
check-qmp:
	@set -eu; bin=$$(mktemp ./vtee-lifecycle.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c lifecycle.c -o "$$bin"; \
	python3 qmp.py "$$bin"

.PHONY: check-wait check-hosted
check: check-wait
check-wait:
	@set -eu; bin=$$(mktemp ./vtee-wait.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c wait.c -o "$$bin"; \
	"$$bin"

HOSTED_REF := 5cd1e96b2cc50774458b0c9fb12bf13623039b95
check-hosted:
	@set -eu; dir=$$(mktemp -d ./vtee-ref.XXXXXX); trap 'rm -rf "$$dir"' EXIT; \
	mkdir -p "$$dir/loader/ko-hosted" "$$dir/abi"; \
	for f in loader/ko-hosted/events.h abi/hosted-abi.h; do \
		git -c safe.directory="$(abspath ../..)" show "$(HOSTED_REF):$$f" >"$$dir/$$f"; \
	done; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG -DHOSTED_REFERENCE -I"$$dir" vtee.c wait.c -o "$$dir/test"; \
	"$$dir/test"

.PHONY: check-claim check-release
check: check-claim
check-claim:
	@set -eu; bin=$$(mktemp ./vtee-claim.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c claim.c -o "$$bin"; \
	"$$bin"

check-release: check-smp-release
	@set -eu; (cd .build && sha256sum -c ../hosted-0.3.sha256 >/dev/null); \
	bin=$$(mktemp ./vtee-ref.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	for suite in wait claim clock profiles; do \
		$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG -DHOSTED_REFERENCE -I.build vtee.c smp.c instances.c "$$suite.c" -o "$$bin"; \
		"$$bin"; \
	done

.PHONY: prepare-release
prepare-release:
	python3 reference.py

.PHONY: check-clock
check: check-clock
check-clock:
	@set -eu; bin=$$(mktemp ./vtee-clock.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c clock.c -o "$$bin"; \
	"$$bin"

.PHONY: check-profiles
check: check-profiles
check-profiles:
	@set -eu; bin=$$(mktemp ./vtee-profiles.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c smp.c instances.c profiles.c -o "$$bin"; \
	"$$bin"

.PHONY: check-smp check-smp-release
check: check-smp
check-smp-release: SMP_FLAGS := -DHOSTED_REFERENCE -I.build
check-smp check-smp-release:
	@set -eu; if test "$@" = check-smp-release; then (cd .build && sha256sum -c ../hosted-0.3.sha256 >/dev/null); fi; \
	bin=$$(mktemp ./vtee-smp.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG -pthread $(SMP_FLAGS) vtee.c smp.c smp-test.c -o "$$bin"; \
	"$$bin"

.PHONY: check-health
check: check-health
check-health:
	@set -eu; bin=$$(mktemp ./vtee-health.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c smp.c health.c -o "$$bin"; \
	"$$bin"

.PHONY: report
report:
	python3 report.py

.PHONY: check-groups
check: check-groups
check-groups:
	@set -eu; bin=$$(mktemp ./vtee-groups.XXXXXX); trap 'rm -f "$$bin"' EXIT; \
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -UNDEBUG vtee.c smp.c instances.c groups.c -o "$$bin"; \
	"$$bin"
