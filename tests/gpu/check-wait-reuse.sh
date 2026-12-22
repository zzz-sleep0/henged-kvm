#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the patched Guest code on a development host without a GPU.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
file=arch/arm64/machine/kgsl.c
git -C "$build" init -q
for patch in "$root"/patches/0*.patch; do
	git -C "$build" apply --include="$file" "$patch"
done
# Use the real driver structures and complete request/response path. Only
# replace kernel primitives and the hostcall, never the completion logic.
awk '
	/^struct retired_stamp [{]/ { copy = 1 }
	/^static int ring_attach\(/ { copy = 0 }
	/^static int ring_reserve\(/ { copy = 1 }
	/^static int exchange\(/ { exit }
	copy { print }
' "$build/$file" > "$build/guest-ring.inc"
${CC:-cc} ${CFLAGS:--O2} -std=gnu11 -Wall -Wextra -Werror -UNDEBUG \
	-I"$build" -I"$root/abi" "$root/tests/gpu/wait-reuse.c" \
	${LDFLAGS:-} -o "$build/wait-reuse"
"$build/wait-reuse"
