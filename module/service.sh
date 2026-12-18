#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
MODDIR=${0%/*}
[ -f /data/adb/hosted/autoload ] || exit 0
[ ! -e "$MODDIR/disable" ] && [ ! -e "$MODDIR/remove" ] || exit 0
umask 077
sh "$MODDIR/ctl.sh" boot > /data/adb/hosted/boot.log 2>&1
