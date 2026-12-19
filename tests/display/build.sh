#!/bin/sh
set -eu
: "${DRM_PREFIX:?Set DRM_PREFIX to the ARM64 usr directory containing libdrm}"
dest=$(mktemp -d)
trap 'rm -rf "$dest"' EXIT
"${CC:-aarch64-linux-gnu-gcc}" -Wall -Wextra -Werror -static -O2 \
 -I"$DRM_PREFIX/include" -I"$DRM_PREFIX/include/libdrm" \
 "$(dirname "$0")/scanout.c" "$DRM_PREFIX/lib/aarch64-linux-gnu/libdrm.a" -lm -o "$dest/init"
(cd "$dest"; echo init | busybox cpio -o -H newc) > "${1:-scanout.cpio}"
