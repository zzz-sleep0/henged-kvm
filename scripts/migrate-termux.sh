#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# One-time move after hosted update. Run as root with all guests stopped.
set -eu
export PATH=/system/bin
umask 077
old=/data/adb/hosted
new=/data/local/hosted-linux
mod=/data/adb/modules/hosted_linux
[ "$(id -u)" = 0 ] && [ -d "$old/machine" ] && [ -x "$new/machine/hosted" ] || exit 1
exec 9>>"$old/lock" 8>>"$old/machine/pid" 7>>"$new/lock" 6>>"$new/machine/pid"
flock -n 9 9>&9
flock -n 8 8>&8
flock -n 7 7>&7
flock -n 6 6>&6
if [ -d /sys/module/hosted_guest ] || [ -e /dev/hkvm ]; then
    echo "Stop guests and unload hosted_guest first" >&2
    exit 1
fi
[ "$(stat -c %d "$old")" = "$(stat -c %d "$new")" ] || exit 1
set -- rootfs.ext4 rootfs.squashfs rootfs.ext4.bak vms config machine/persistent machine/net.dns machine/disk.sha256
if [ -d "$old/disks" ] && [ -L "$new/disks" ]; then
    [ "$(readlink "$new/disks")" = /data/data/com.termux/files/home/.local/share/hosted/disks ] || exit 1
    for file in "$old/disks"/* "$old/disks"/.[!.]*; do
        [ -e "$file" ] || continue
        [ -f "$file" ] || exit 1
        set -- "$@" "disks/${file##*/}"
    done
else
    set -- "$@" disks
fi
for f do
    [ ! -L "$old/$f" ] || exit 1
    [ -e "$old/$f" ] || continue
    if [ "$f" = vms ] && [ -d "$new/vms" ]; then rmdir "$new/vms" || exit 1; fi
    if [ -e "$new/$f" ] || [ -L "$new/$f" ]; then echo "Conflict: $f" >&2; exit 1; fi
done
if [ -d "$mod" ]; then
    grep -qx 'id=hosted_linux' "$mod/module.prop"
    touch "$mod/disable"
fi
for f do
    [ -e "$old/$f" ] || continue
    mv "$old/$f" "$new/$f"
    echo "Moved $f"
done
if [ -d "$mod" ]; then touch "$mod/remove"; fi
