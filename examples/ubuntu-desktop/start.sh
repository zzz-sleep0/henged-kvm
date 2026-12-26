#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run in a private VM directory. The system disk is writable.
set -eu
umask 077
qemu=${QEMU:-qemu-system-aarch64}
fw=${FIRMWARE_DIR:-${PREFIX:-/usr}/share/qemu}
iso=${ISO:-ubuntu-26.04.1-desktop-arm64.iso}
disk=${DISK:-disk.qcow2}
if [ -s vm.pid ] && kill -0 "$(cat vm.pid)" 2>/dev/null; then
    echo 'VM already running in this directory' >&2
    exit 1
fi
[ -c /dev/kvm ] || { echo 'Missing /dev/kvm' >&2; exit 1; }
[ -f "$disk" ] && [ -w "$disk" ] || { echo "Need a writable qcow2 disk: $disk" >&2; exit 1; }
case "${1:-install}" in
    install)
        [ -r "$iso" ] || { echo "Missing ISO: $iso" >&2; exit 1; }
        set -- -drive "if=none,id=cd,media=cdrom,format=raw,readonly=on,file=$iso" \
            -device scsi-cd,id=installer,drive=cd,bus=scsi0.0,channel=0,scsi-id=1,lun=0,bootindex=1 ;;
    disk) set -- ;;
    *) echo 'Use sh start.sh install or sh start.sh disk' >&2; exit 2 ;;
esac
[ -e vars.fd ] || cp "$fw/edk2-arm-vars.fd" vars.fd
log="$(date +%Y%m%d-%H%M%S)"
exec "$qemu" \
  -name Ubuntu-Desktop -no-user-config -nodefaults -daemonize -pidfile vm.pid \
  -machine virt,highmem=on,gic-version=2,acpi=off,virtio-mmio-transports=0 \
  -accel kvm,kernel-irqchip=off -cpu host -smp 8,sockets=1,cores=8,threads=1 -m 6G \
  -drive "if=pflash,unit=0,format=raw,readonly=on,file=$fw/edk2-aarch64-code.fd" \
  -drive if=pflash,unit=1,format=raw,file=vars.fd \
  -device virtio-scsi-pci,id=scsi0 \
  -drive "if=none,id=system,format=qcow2,file=$disk" \
  -device scsi-hd,drive=system,bus=scsi0.0,channel=0,scsi-id=0,lun=0,bootindex=2 \
  "$@" \
  -device virtio-gpu-pci -device qemu-xhci,id=xhci \
  -device usb-kbd,bus=xhci.0 -device usb-tablet,bus=xhci.0 \
  -netdev user,id=net0,ipv6=off -device virtio-net-pci,netdev=net0,romfile= \
  -device virtio-rng-pci -serial "file:$log.uart" -monitor none \
  -qmp unix:qmp.sock,server=on,wait=off -display none -vnc 127.0.0.1:0,share=force-shared \
  >"$log.stdout" 2>"$log.stderr"
