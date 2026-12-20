#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the installer and boot policy with fake sysfs, KO and VMM.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ZIPFILE=$(realpath "$1")
cd "$tmp"
unzip -q "$ZIPFILE" customize.sh
abort() { echo "$*" >&2; exit 1; }
ui_print() { echo "$*"; }
set_perm_recursive() { :; }
set_perm() { chmod "$4" "$1"; }
uname() { if [ "$1" = -m ]; then echo aarch64; else echo "$release"; fi; }
for release in 6.1.157-android14-11 6.6.127-android15-8; do
    MODPATH=$tmp/$release
    mkdir "$MODPATH"
    sed -i "s|/sys/module/hosted_guest|$tmp/ko|g" customize.sh
    . ./customize.sh
    test ! -e "$MODPATH/webroot"
    test -x "$MODPATH/machine/hosted"
    test "$(find "$MODPATH" -name '*.ko' | wc -l)" = 1
done
mkdir mock
export PATH="$tmp/mock:$PATH"
printf '#!/bin/sh\necho 0\n' >mock/id
printf '#!/bin/sh\necho %s\n' "$release" >mock/uname
printf '#!/bin/sh\nmkdir %s/ko\n' "$tmp" >mock/insmod
printf '#!/bin/sh\nrmdir %s/ko\n' "$tmp" >mock/rmmod
chmod +x mock/*
cd "$MODPATH"
sed -i "s|/data/adb/hosted|$tmp/data|g;s|/sys/module/hosted_guest|$tmp/ko|g;s|/dev/hkvm|/dev/null|g" ctl.sh service.sh uninstall.sh
sed -i 's/\[ ! -e \/dev\/null \]/true/' ctl.sh
printf '#!/bin/sh\ntest "$1" = status\n' >machine/hosted
(cd machine && sha256sum hosted input hosted_guest.ko kernel >SHA256SUMS)
ctl() { sh ./ctl.sh "$@"; }
reject() { if ctl "$@"; then abort "unexpected success $*"; fi; }
sh ./service.sh
reject enable
reject start
reject boot
test ! -d "$tmp/ko"
ctl load
test ! -e "$tmp/data/autoload"
ctl enable
ctl unload
sh ./service.sh
test -d "$tmp/ko"
ctl disable
ctl unload
sh ./service.sh
test ! -d "$tmp/ko"
ctl load
ctl enable
ctl unload
echo upgrade >>machine/input
ctl boot
ctl unload
echo upgrade >>machine/hosted_guest.ko
(cd machine && sha256sum hosted input hosted_guest.ko kernel >SHA256SUMS)
reject boot
test ! -d "$tmp/ko"
ctl load
test ! -e "$tmp/data/autoload"
ctl unload
echo "PASS KMI selection, manual gate, opt-in boot, disable and upgrade"
