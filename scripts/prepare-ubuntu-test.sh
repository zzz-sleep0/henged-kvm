#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Offline disposable ARM64 Noble regression disk. Never run on a user disk.
# Usage: sh scripts/prepare-ubuntu-test.sh noble-server-cloudimg-arm64.img NEW_DIR
set -eu
umask 077
test "$#" = 2
source_img=$(realpath "$1")
mkdir "$2"
cd "$2"
qemu-img convert -f qcow2 -O raw "$source_img" full.raw
trap 'rm -f full.raw root.raw' EXIT
python3 - <<'PY'
import struct
with open('full.raw','rb') as src, open('root.raw','xb') as dst:
    src.seek(512)
    assert src.read(8) == b'EFI PART'
    src.seek(1024)
    assert src.read(16) == bytes.fromhex('af3dc60f838472478e793d69d8477de4')
    src.seek(1056)
    start, end = struct.unpack('<QQ',src.read(16))
    assert 34 <= start < end < 2**28
    src.seek(start*512)
    left = (end-start+1)*512
    while left:
        b = src.read(min(left, 2**20))
        if not b:
            raise ValueError('truncated GPT partition')
        if b.count(0) == len(b):
            dst.seek(len(b),1)
        else:
            dst.write(b)
        left -= len(b)
    dst.truncate()
PY
debugfs -R 'cat /etc/fstab' root.raw | grep '^LABEL=cloudimg-rootfs' > fstab
cat >test.service <<'UNIT'
[Unit]
Description=Hosted guest reboot regression
After=serial-getty@hvc0.service
[Service]
Type=simple
ExecStart=/bin/sh -c 'sleep 8; if test -e /var/tmp/test-booted; then echo UBUNTU-REBOOT-PASS >/dev/hvc0; systemctl poweroff; else touch /var/tmp/test-booted; echo UBUNTU-FIRST-BOOT >/dev/hvc0; systemctl reboot; fi'
UNIT
cat >commands <<'COMMANDS'
rm /etc/fstab
write fstab /etc/fstab
write /dev/null /etc/cloud/cloud-init.disabled
write test.service /etc/systemd/system/hosted-test.service
symlink /etc/systemd/system/multi-user.target.wants/hosted-test.service ../hosted-test.service
COMMANDS
for unit in multipathd.service multipathd.socket snapd.service snapd.socket snapd.seeded.service systemd-networkd-wait-online.service; do
    echo "symlink /etc/systemd/system/$unit /dev/null" >>commands
done
debugfs -w -f commands root.raw
debugfs -R 'cat /etc/systemd/system/hosted-test.service' root.raw | cmp test.service -
e2fsck -fn root.raw
qemu-img convert -f raw -O qcow2 root.raw reboot-test.qcow2
qemu-img check reboot-test.qcow2
