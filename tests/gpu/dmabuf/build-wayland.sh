#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
src=$(dirname "$0")
proto=${WAYLAND_PROTOCOLS:-$(pkg-config --variable=pkgdatadir wayland-protocols)}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
for name in xdg-shell presentation-time; do
	xml="$proto/stable/$name/$name.xml"
	wayland-scanner client-header "$xml" "$tmp/$name.h"
	wayland-scanner private-code "$xml" "$tmp/$name.c"
done
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 -I"$tmp" "$src/wayland.c" \
	"$tmp"/*.c $(pkg-config --cflags --libs wayland-client) -o "${1:-wayland-test}"
