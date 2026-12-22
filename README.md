# Hosted Linux on ARM64

**English** · [简体中文](README.zh-CN.md)

Hosted Linux runs a separate, patched Linux kernel on an Android ARM64 host without EL2. The guest and host both execute at EL1. A host kernel module manages the vCPU, and a userspace virtual machine monitor (VMM) provides the disk and network devices.

> **Use only trusted guests on a test device.** There is no hardware isolation between the two kernels. A guest fault or stalled instruction stream can corrupt or hang the host. A stop request depends on a hostcall or host IRQ handoff.

**[Download a machine package](https://github.com/zzz-sleep0/hosted-linux-guest/releases/latest)** · [Installation](#install-a-machine-package)

## Install in Termux

Download `hosted.deb` into a directory accessible from standard ARM64 Termux. Install as the Termux user. Deployment and VM management use `su` for root access.

```sh
apt install ./hosted.deb
hosted update
hosted
```

After upgrading, stop the VM and run `hosted update` or select one component with `hosted update hosted`, `hosted update ko` or `hosted update guest`. The runtime selects Android 14 / 6.1 or Android 15 / 6.6 (offline validation only). Library images live in the root-managed Termux directory `~/.local/share/hosted/disks/`. The runtime, profiles and legacy default images stay in `/data/local/hosted-linux/`. Export disks before clearing Termux data or uninstalling Termux. No Guest GBM build is required for installation.

To migrate, shut down the guest and unload the old KO. After `hosted update`, run `su -c 'sh -s' < scripts/migrate-termux.sh` from the source tree. This moves disks and profiles and marks the old module for removal. It stops on data conflicts.

## What works

One guest supports 1–8 vCPUs, defaulting to host CPUs 0–7. Use `./hosted start --cpus 3 --pin 6,2,4` to map vCPUs 0, 1 and 2 to online host CPUs 6, 2 and 4. Check for `0-2` with `cat /sys/devices/system/cpu/online` in the guest. Pinning is one-to-one and fixed at startup.

On an Android ARM64 test device, Arch Linux ARM booted to a systemd login on `hvc0`. Tests covered a cold boot with persistent files, DHCP, DNS and installing `fastfetch` with pacman.

**Experimental Adreno acceleration** is off by default. Pair the Guest, KO and VMM from this branch, then enable KGSL in a VM’s hardware settings or pass `--gpu kgsl` to `hosted start`. A KGSL build of Mesa in the Guest can run Vulkan compute and offscreen OpenGL ES. Only use trusted workloads. The Android driver executes real GPU commands. See [setup, limitations and device tests](docs/HOSTED-KGSL.md).

| Component | Responsibility |
|---|---|
| [Guest Linux](docs/PATCH-SERIES.md) | Boot adaptation and paravirtual operations through the Hosted ABI. The standard Linux `virtio-blk` and `virtio-net` drivers use the Hosted VirtIO transport. |
| [Kernel backend](loader/ko-hosted/) | VM and vCPU lifetime, guest RAM, CPU context, virtual time, IRQ handoff and device notifications. |
| [Userspace VMM](vmm/) | VirtIO configuration, queue processing, disk image I/O and optional IPv4 networking through libslirp. |

A single device `/dev/hkvm` provides [management ioctls](abi/hosted-uapi.h) and [device frames](abi/hosted-io.h). Components can be replaced independently when their interfaces agree. Repack old raw inputs with the original Image and System.map. Use trusted firmware only.

In the numeric fallback menu, select a VM and use **4 → 3** to copy an ext4 or SquashFS image from an absolute path, **4 → 4** to populate sparse ext4 from a rootfs tarball, or **4 → 8** to export an offline disk as tar. Use **3 → 6** for per-VM boot settings with the packaged Hosted kernel. Use **5** to save settings in `vms/<name>/config`, then **1** to start one. Only one VM runs at a time. New QCOW2 imports are disabled. Existing linear Hosted copies can still be exported.

See [Booting with an external Ubuntu initramfs](docs/EXTERNAL-INITRD.md) for the CLI, tested image and limitations (Chinese).

The CI artifact `hosted-vmm-arm64` includes one static executable. With the matching module loaded, run this from the machine directory.

```sh
./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4
```

## Use a provisioned Android device

With a matching bundle and root filesystem installed, open the Chinese-language menu from Termux with root access.

```sh
hosted
```

The fullscreen VM list is ordered by last successful start. Create a VM or disk from LXC Images (ARM64, HTTPS and SHA-256, requires curl) or import a rootfs tarball or whole-disk ext4 file by absolute path. The menu boots the private copy. Source removal requires a separate confirmation. Use ↑ ↓ to move, Enter to open, Esc to go back and Ctrl+C to return home. Exit from the home page. In the guest console, enter `.exit` on its own line to detach.

Leaving a modified settings page prompts you to save, discard or cancel with ← → and Enter. Disk operations and password changes take effect separately. To reset an existing password, shut down and unmount the private writable whole-disk ext4 image. The reset unlocks the password and needs space for a sparse copy. All VMs sharing this disk see the change.

The numeric paths below apply to `TERM=dumb ./hosted menu` compatibility mode.

| Keys | Actions |
|---|---|
| 1 | While running, open power controls for shutdown via console, reset or forced stop |
| 3 | Set vCPUs, pinning, RAM, networking and Linux boot options |
| 4 | Manage disks and import or export a rootfs |
| 5 | Save settings for this VM or name a copy of the default configuration |
| 7 | Return to the VM list |
| 6 | Inspect status and logs, verify the bundle or open advanced controls |

During **4 → 4**, choose **1** to reset a local password (including a locked root password) or create an unprivileged user, or **2** to preserve accounts. Enter passwords at the hidden terminal prompt only. This changes the new disk only. Login policies still apply.

After shutdown, unmount the image and choose **4 → 5** to grow the sparse ext4 disk to a new total size in whole GiB. Allow space for a copy of the data and filesystem metadata. Future writes consume host space. **4 → 6** shows actual allocation and manages the selected disk’s backup at `../disks/.bak.NAME` or `../rootfs.ext4.bak` for the default disk. A successful grow or manual backup replaces the previous backup. Restore discards newer changes. After verifying boot, shut down and select **4 → 6 → 3** to delete the backup.

Explicit `./hosted menu` also works. The original commands remain available for scripts. Skip `start` if the guest is already running.

```sh
./hosted status
./hosted start
./hosted console
```

Log in with the guest's own account. Type `.exit` on a line by itself to detach and leave the guest running. Use `./hosted log` on Android to inspect boot output.

**Shut down cleanly.** Run `systemctl poweroff` inside the guest. A managed guest unloads the module on exit. Check with `./hosted status`. Forcing `stop` or `reset` on a running VM can lose unflushed writes.

## Storage and networking

| Mode | Files under `/data/local/tmp/hl` | What survives a reboot |
|---|---|---|
| Default | `rootfs.squashfs` with a RAM overlay | Only the original image contents |
| Persistent | `rootfs.ext4` and the `machine/persistent` marker | Files, packages and settings written to ext4 |

To create a new 4 GiB sparse image on the Linux build host, run this as root from the repository root with the source image in place.

```sh
vmm/make-ext4-root rootfs.squashfs rootfs.ext4 4096
```

With the VM off, install the new image with mode `0600` in the Android directory above and run `touch machine/persistent` there. Keep the original SquashFS file for explicit verification. The conversion excludes temporary overlay changes. Verify the mounted root with `findmnt /` inside the guest.

The writable disk supports `fstrim` and zero writes. Discard can reclaim space when the host filesystem supports hole punching. The guest seeds its wall clock from Android before mounting the root disk. After boot, the guest controls its own clock.

The packaged VMM includes libslirp. Put a reachable IPv4 DNS server address in `machine/net.dns` before starting. DHCP supplies the guest address, route and DNS. VirtIO reports an MTU of 1500. Omit the file to run without a NIC.

## Install a machine package

The [build workflow](.github/workflows/release.yml) builds the guest and VMM once and compiles the same backend source separately for each KMI. Select the Actions artifact by the **host kernel** (`uname -r`). These builds target ARM64, 4 KiB pages and 39-bit kernel virtual addresses.

| Kernel release example | Machine artifact | Module and separate firmware |
|---|---|---|
| `6.1.157-android14-…` | `hosted-machine-android14-6.1` | `hosted-android14-6.1` |
| `6.6.127-android15-…` | `hosted-machine-android15-6.6` | `hosted-android15-6.6` |

Download the matching `hosted-machine-<KMI>.tar.gz` and its `.sha256` file from Releases. Device testing covers 6.1. Validation for 6.6 is offline only. For an Actions ZIP, extract it and rename its outer `SHA256SUMS` to the tarball name plus `.sha256`. Place both files alongside a trusted `rootfs.squashfs` in a new private directory on Android as root. Use the matching KMI below. For an upgrade, shut down the old VM and keep the old directory and persistent disk intact until the new installation is verified.

```sh
set -e
umask 077
KMI=android14-6.1
test ! -e machine
sha256sum -c "hosted-machine-$KMI.tar.gz.sha256"
tar -xzf "hosted-machine-$KMI.tar.gz"
cd machine
chmod 700 . hosted
sha256sum -c SHA256SUMS
cp SHA256SUMS checksums
sha256sum ../rootfs.squashfs >> checksums
./hosted verify
```

The archive contains the VMM, KO, ordered firmware and KMI marker. Supply the root filesystem separately and verify its provenance before recording its hash. For interactive setup, run `./hosted` after `chmod` and choose **6 → 4**. On first use, the manager checks the four packaged files and host release before creating `checksums` with the additional disk hash. It never replaces an existing manifest. A target kernel can still reject a verified bundle.

### Try a disposable disk first

The optional `hosted-smoke-arm64` artifact provides a small BusyBox test environment. Verify the tarball using its own checksum file, unpack it into an empty directory, then run `cd smoke && sha256sum -c SHA256SUMS`. Keep the two artifact manifests separate. Install the machine package inside `smoke/` using the steps above, with the machine tarball and its checksum file in a different directory. Keep personal disks outside this test.

1. From `smoke/machine`, run `./hosted start --cpus 1`. Wait for `./hosted status` to report `Guest off` and check `./hosted log` for `SMOKE PASS read-only`.
2. In that same test directory, run `touch persistent` and start again. Expect `SMOKE PASS BLKZEROOUT`, `SMOKE PASS FITRIM` and `SMOKE PASS clean remount`. The write-zeroes test uses guard pages in the reserved tail beyond ext4.
3. Once off, start a third time. Expect `SMOKE PASS cold boot` and a clean remount. Each boot powers off automatically. Save `console` and `vmm.log` before the next start. Treat any `SMOKE FAIL` as a failed test.

## Build and verify

Skip the following build steps when using a machine package.

1. **Guest** — Run [guest](.github/workflows/guest.yml) in GitHub Actions. The workflow applies the numbered patches to pinned Linux v7.4-rc5 on ARM64 with LLVM 18. Extract `guest-arm64-4k` and keep its directory layout, including `.config` and the ABI headers.
2. **Host module** — Prepare a [matching Android kernel build tree](docs/LOCAL-KO-BUILD.md) with generated headers, symbol CRCs and the required BTF inputs. On native ARM64 Linux, set the paths below and use a fresh bundle directory.
3. **VMM** — One hosted executable includes networking, KGSL and VDRM. Install the static libraries from the workflow and the [Android tools](vmm/android/README.md). Use make -C vmm to iterate. The KO only needs KDIR. Guest patches trigger only the guest build.

```sh
GUEST_DIR=/path/to/guest-arm64-4k
KDIR=/path/to/host/kernel-build
make -C vmm check
make -C loader/ko-hosted KDIR="$KDIR" LLVM=-18 modules
make -C loader/ko-hosted GUEST_DIR="$GUEST_DIR" prepare
```

The build does not load a module. Passing offline checks cannot guarantee that a vendor kernel will accept the module or boot the guest.

## Android bundle layout

Run `./hosted start` inside `/data/local/tmp/hl/machine`. It loads the module, and starts a background VMM with 512 MiB of guest RAM. The first console output signals boot progress. Use `./hosted console` to follow it. Keep `machine/` private to root. Supply a compatible ARM64 guest root filesystem with systemd and a serial login on `hvc0` separately.

| File | Contents |
|---|---|
| `machine/hosted` | Executable built from `vmm/hosted` |
| `machine/hosted_guest.ko` | Module from the verified bundle |
| `machine/input` | `loader/ko-hosted/input` = Image + System.map + guest.dtb + hkvm_layout |
| `machine/kernel` | Copy the package's KMI marker. For a local build against the exact host, use its full `uname -r` |
| `machine/checksums` | From inside `machine/`, run `sha256sum hosted input hosted_guest.ko kernel ../rootfs.squashfs > checksums` after verifying the files |

## Local development

Only guest patches, guest configuration, initramfs and guest ABI changes trigger guest on push. Run release manually after local validation. It builds the guest, both KMI modules, Android assets, VMM and packages in sequence. Publishing requires a v* tag and the publish option.

Run individual targets from the repository root. The guest target only packs a downloaded kernel with the device tree. Stop the VM before deploying into an existing standalone machine directory. Deployment replaces only the named file and refuses module symlinks. Reload the KO after replacing it. Explicit verify detects local changes against the release manifest. Development does not require regenerating it.

```sh
make -j8 hosted
make -j8 ko KDIR=/path/to/ddk
make guest GUEST_DIR=/path/to/guest-arm64-4k
make termux INPUT=/path/to/input KO61=/path/to/6.1.ko KO66=/path/to/6.6.ko
make deploy-hosted MACHINE=/path/to/machine
make deploy-ko MACHINE=/path/to/machine
make deploy-guest MACHINE=/path/to/machine
```

## Further reading

- [VMM operation and tests (Chinese)](vmm/README.md) · [VirtIO data path](docs/HOSTED-VIRTIO.md)
- [Guest patch architecture](docs/GUEST-PATCH-ARCHITECTURE.md) · [KO runtime](docs/KO-RUNTIME-ARCHITECTURE.md)
- [Hostcall ABI](docs/HOSTED-ABI-MATRIX.md) · [State ownership](docs/HOSTED-STATE-MATRIX.md) · [Context switch contract](docs/SYSTEM-STATE-CONTRACT.md)
- [KVM/ARM64 coverage](docs/KVM-HOSTED-COVERAGE.md) · [Retired KPM implementation](docs/KPM-RUNTIME.md)
