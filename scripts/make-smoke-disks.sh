#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build disposable ARM64 media in a new directory. No mounts or host block I/O.
set -eu
umask 077
test "$#" = 1 || { echo "usage: $0 NEW_DIRECTORY" >&2; exit 2; }
test "$(uname -m)" = aarch64 || { echo "Build on ARM64 Linux" >&2; exit 1; }
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -- "$1"
cd "$1"
tree=$(mktemp -d .root.XXXXXXXX)
trap 'rm -rf -- "$tree"' EXIT
mkdir "$tree/bin" "$tree/sbin" "$tree/dev" "$tree/etc" "$tree/proc" "$tree/sys" "$tree/tmp"
install -m 755 "$src/../initramfs/hosted/busybox" "$tree/bin/"
ln -s busybox "$tree/bin/sh"
install -m 755 "$src/smoke/init" "$tree/sbin/init"
mksquashfs "$tree" rootfs.squashfs -all-root -noappend -comp gzip -no-progress
touch "$tree/hosted-disposable-range-test"
"${CC:-cc}" -O2 -static -Wall -Wextra -Werror "$src/smoke/range.c" -o "$tree/bin/range-test"
mkfs.ext4 -q -b 4096 -m 0 -L HOSTED_SCRATCH -E root_owner=0:0 -d "$tree" rootfs.ext4 64M
e2fsck -fn rootfs.ext4
# A marked tail beyond ext4, reserved for BLKZEROOUT and the guard pages.
python3 - <<'PY'
with open("rootfs.ext4", "ab") as disk:
    if disk.tell() != 64 * 1024**2:
        raise SystemExit("Unexpected ext4 size")
    disk.write(b"\xa5" * (2 * 1024**2))
PY
chmod 600 rootfs.ext4 rootfs.squashfs
sha256sum rootfs.squashfs rootfs.ext4 > SHA256SUMS
sha256sum -c SHA256SUMS
