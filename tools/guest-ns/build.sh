#!/bin/sh
set -eu
out=${1:?provide a new output squashfs path}
here=$(dirname "$0")
tree=$(mktemp -d)
trap 'rm -rf "$tree"' EXIT
mkdir "$tree/sbin" "$tree/proc" "$tree/mnt" "$tree/dev" "$tree/cg"
chmod 755 "$tree"
${CC:-cc} -static -Os -s -Wall -Wextra -Werror "$here/init.c" -o "$tree/sbin/init"
readelf -h "$tree/sbin/init" | grep -q AArch64
mksquashfs "$tree" "$out" -comp xz -all-root -noappend -processors 2 -quiet
