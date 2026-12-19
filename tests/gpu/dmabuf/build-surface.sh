#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build the optional Android test companion, not the ARM64 Linux Guest.
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
: "${ANDROID_CC:=aarch64-linux-android36-clang}"
: "${SMALI:=smali}"
"$ANDROID_CC" -std=gnu11 -Wall -Wextra -Werror -O2 -fPIC -shared \
	-Wl,-z,defs,-z,max-page-size=16384 "$here/surface.c" \
	"$here/../../../vmm/android/surface.c" -landroid -o libhosted_surface.so
"$SMALI" assemble --api 33 "$here/HostedSurface.smali" -o HostedSurface.dex
