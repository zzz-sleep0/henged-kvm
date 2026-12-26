# SPDX-License-Identifier: GPL-2.0
# Executed by /bin/busybox sh from the read-only ext2 root.
set -eu
bb=/bin/busybox
[ "$($bb uname -sm)" = "Linux aarch64" ]
[ -r /proc/1/status ]
$bb cat /etc/issue | $bb tr a-z A-Z > /tmp/issue
[ "$($bb cat /tmp/issue)" = "SPARSE-HENGE EXT2 ROOT" ]
$bb cp /bin/busybox /tmp/copy
$bb cmp /bin/busybox /tmp/copy
$bb rm /tmp/copy /tmp/issue
echo 'Sparse-Henge BusyBox shell, pipe and tmpfs OK'
