# Alpine ARM64 on stock QEMU

The Linux Containers Alpine 3.22 ARM64 default **virtual machine** image contains a GPT, an EFI system partition, GRUB, a kernel, an initramfs and an ext4 root. It is preinstalled. A container tarball or a squashfs image cannot be used in its place here.

## Download a clean base

Run from the project root. Install curl, Python 3, qemu-img and QEMU for AArch64 with the KVM accelerator. Supply the standard EDK2 firmware pair for QEMU virt. Each uncompressed flash file should be 64 MiB.

~~~sh
python3 scripts/fetch-lxc-alpine.py alpine.qcow2
qemu-img info -f qcow2 alpine.qcow2
qemu-system-aarch64 -accel help
~~~

The downloader reads the official HTTPS index at [Linux Containers](https://images.linuxcontainers.org/), selects the newest listed ARM64 default build with a VM disk, checks the size and digest against the index and SHA256SUMS, then runs qemu-img check. The two metadata files come from the same server. This checks integrity without independent signature authentication. The base is made read-only. Keep it at the same path while overlays depend on it.

The test image used here was built on 2026-12-18 at 13:01, product `alpine:3.22:arm64:default`, 67,829,760 bytes with a virtual size of 4 GiB. Its SHA-256 was `94feb700b484fba3f47f73a8d0790df0bacdae9dc311ac38eb3a6de7518ccc18`. Later builds can differ. This disk contains Alpine 3.22.8 with Linux 6.12.122-0-virt.

## Run the regression

Use a root shell with access to the files. Choose the module for the running Android KMI. Check that no other provider owns /dev/kvm before loading. Use the actual path to the matching module if the Termux selector is not installed.

~~~sh
set -e
test ! -e /dev/kvm && test ! -e /sys/module/henged_kvm || exit 1
insmod "$(henged-kvm ko-path)"
trap 'rmmod henged_kvm' EXIT
make check-lxc QCOW2="$PWD/alpine.qcow2" BIOS=/path/to/edk2 LOGS="$PWD/alpine-run" ROUNDS=2
~~~

The test requires a new state directory. It writes its own overlay, a private copy of the firmware variables, one argument manifest and logs for each boot. It checks QMP KVM status, EDK2, GRUB, the kernel, the ext4 root mount, OpenRC, the serial login prompt and guest poweroff. It issues QMP system_powerdown and checks the overlay between cold boots. The timeout defaults to 1800 seconds per round. The script does not enter a password. A login prompt alone does not verify account access, DNS or persistence of a particular file.

## Interactive console

Use a separate overlay and NVRAM for interactive use. Run the creation steps only once, in an empty directory. Set BASE and BIOS to absolute paths. Start with the same module loaded as above.

~~~sh
BASE=/path/to/alpine.qcow2
BIOS=/path/to/edk2
test ! -e system.qcow2 && test ! -e vars.fd || exit 1
qemu-img create -f qcow2 -F qcow2 -b "$BASE" system.qcow2
cp "$BIOS/edk2-arm-vars.fd" vars.fd
chmod 600 vars.fd
~~~

Run the following command on each start. The Linux console appears after PCI initialization. The PL011 firmware log is available earlier. With a multiplexed chardev, press Ctrl+A then C to switch between the serial console and the QEMU monitor. Use `system_powerdown` in the monitor after acpid starts. This requests an orderly guest shutdown. A login account must be provisioned separately according to the guest image policy.

~~~sh
qemu-system-aarch64 -accel kvm -M virt -cpu host -smp 1 -m 768M \
  -nodefaults -display none -no-reboot \
  -serial file:firmware.log -chardev stdio,id=ser,signal=off,mux=on \
  -object monitor-hmp,id=hmp,chardev=ser,readline=on -device pci-serial,chardev=ser \
  -drive "if=pflash,unit=0,format=raw,readonly=on,file=$BIOS/edk2-aarch64-code.fd" \
  -drive if=pflash,unit=1,format=raw,file=vars.fd \
  -drive if=none,id=os,format=qcow2,file=system.qcow2 \
  -device virtio-scsi-pci,id=scsi -device scsi-hd,drive=os,bus=scsi.0,bootindex=1 \
  -netdev user,id=lan -device virtio-net-pci,netdev=lan,romfile=
~~~

This uses stock QEMU 11.1.4 with no inbound port forwarding. Alpine GRUB includes console=ttyS0, so QEMU provides a PCI serial adapter alongside the PL011. The image's growpart service targets /dev/sda2, which the virtio SCSI device supplies. A virtio block disk appears as /dev/vda. The image can boot with that device too, but its growpart service expects a different name.

Standalone QEMU provides no Incus management channel. OpenRC can report failed incus-agent-setup and incus-agent services while the rest of the system reaches login. The same behavior was observed in a TCG control run. It is safe to keep these messages in the test log. Report any KVM internal error separately, together with the PC and instruction from the error log.

## 实机附加验收

本次测试另用独立的 QCOW2 写入层启用 OpenRC local 服务，运行只用于验收的脚本。它把当前启动 ID 写到 /var/tmp/henge-persistent-test，执行 sync，再次冷启动时打印旧值和当前值。通过条件是旧值与第一轮相同，当前值已变化。额外检查包括挂载标志、网卡地址、默认路由、中断计数、网关回包和镜像站 DNS 解析。这个脚本没有写入日常使用的系统盘。
