#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build in the pinned DDK, export only the inputs needed for host-side checks.
set -euo pipefail
: "${KDIR:?set KDIR to a configured DDK output tree}"
target=${1:?expected KMI}
checks=${2:?expected new verification directory}
root=$(cd "$(dirname "$0")"/.. && pwd)
src=$(realpath "$KDIR/source")
mod="$src/scripts/mod"
test -s "$root/loader/ko-hosted/guest-files.h"
test -s "$src/android/abi_gki_aarch64.stg"
test -s "$KDIR/Module.symvers"
if [[ "$(basename "$KDIR")" != "$target" ]]; then
    echo "Wrong DDK for $target ($KDIR)" >&2
    exit 1
fi

# These ddk-min images comment out two upstream modpost operations. Restore
# export validation and CRC generation in a private host tool. Never modify
# the DDK, Module.symvers, or the linked module.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -E 's@^//([[:space:]]*(check_exports\(mod\);|s->module = exp->module;))$@\1@' \
    "$mod/modpost.c" > "$tmp/modpost.c"
grep -Eq '^[[:space:]]+check_exports\(mod\);$' "$tmp/modpost.c"
grep -Eq '^[[:space:]]+s->module = exp->module;$' "$tmp/modpost.c"
sources=("$tmp/modpost.c" "$mod/file2alias.c" "$mod/sumversion.c")
if [[ -f "$mod/symsearch.c" ]]; then
    sources+=("$mod/symsearch.c")
fi
"${HOSTCC:-clang}" -std=gnu11 -O2 -I "$KDIR/scripts/mod" -I "$mod" \
    "${sources[@]}" -o "$tmp/modpost"
make -C "$KDIR" M="$root/loader/ko-hosted" ARCH=arm64 LLVM="${LLVM:-1}" \
    MODPOST="$tmp/modpost" -j"${JOBS:-$(nproc)}" modules

mkdir "$checks"
mkdir -p "$checks/include/config" "$checks/gki-abi/gki-1"
cp "$KDIR/.config" "$KDIR/Module.symvers" "$checks/"
cp "$KDIR/include/config/kernel.release" "$checks/include/config/"
cp "$src/android/abi_gki_aarch64.stg" "$checks/gki-abi/gki-1/"
