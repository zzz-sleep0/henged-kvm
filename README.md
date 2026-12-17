# Hosted Linux on ARM64

**English** · [简体中文](README.zh-CN.md)

Hosted Linux runs a separate, patched Linux kernel on an Android ARM64 host without EL2. The guest and host both execute at EL1. A host kernel module manages the vCPU, and a userspace virtual machine monitor (VMM) provides the disk and network devices.

> **Use only trusted guests on a test device.** There is no hardware isolation between the two kernels. A guest fault or stalled instruction stream can corrupt or hang the host. A stop request depends on a hostcall or host IRQ handoff.

## What works

One guest supports 1–8 vCPUs, defaulting to host CPUs 0–7. Use `./hosted start --cpus 3 --pin 6,2,4` to map vCPUs 0, 1 and 2 to online host CPUs 6, 2 and 4. Check for `0-2` with `cat /sys/devices/system/cpu/online` in the guest. Pinning is one-to-one and fixed at startup.

On an Android ARM64 test device, Arch Linux ARM booted to a systemd login on `hvc0`. Tests covered a cold boot with persistent files, DHCP, DNS and installing `fastfetch` with pacman.

| Component | Responsibility |
|---|---|
| [Guest Linux](docs/PATCH-SERIES.md) | Boot adaptation and paravirtual operations through the Hosted ABI. The standard Linux `virtio-blk` and `virtio-net` drivers use the Hosted VirtIO transport. |
| [Kernel backend](loader/ko-hosted/) | VM and vCPU lifetime, guest RAM, CPU context, virtual time, IRQ handoff and device notifications. |
| [Userspace VMM](vmm/) | VirtIO configuration, queue processing, disk image I/O and optional IPv4 networking through libslirp. |

A single device `/dev/hkvm` provides [management ioctls](abi/hosted-uapi.h) and [device frames](abi/hosted-io.h). Update the KO, guest and VMM together.

The CI artifact `hosted-vmm-arm64` includes one static executable. With the matching module loaded, run this from the machine directory.

```sh
./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4
```

## Use a provisioned Android device

These commands assume a matching bundle and root filesystem are already installed. From Termux with root access, run the following. Skip `start` if the guest is already running.

```sh
tsu
cd /data/local/tmp/hl/machine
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

With the VM off, install the new image with mode `0600` in the Android directory above and run `touch machine/persistent` there. Keep the original SquashFS file for the VMM checksum check. The conversion excludes temporary overlay changes. Verify the mounted root with `findmnt /` inside the guest.

For networking, build with `SLIRP=1` and put a reachable IPv4 DNS server address in `machine/net.dns` before starting. DHCP supplies the guest address, route and DNS. Omit the file to run without a NIC.

## Build and verify

For Android 14 GKI 6.1, extract the **hosted-android14-6.1** Actions artifact into `bundle/` and verify its checksums. It contains the module, KMI marker and matching firmware. Skip the local Guest and module build steps below.

1. **Guest** — Run [build-hosted](.github/workflows/build.yml) in GitHub Actions. The workflow applies the numbered patches to pinned Linux v7.4-rc5 on ARM64 with LLVM 18. Extract `guest-arm64-4k` and keep its directory layout, including `.config` and the ABI headers.
2. **Host module** — Prepare a [matching Android kernel build tree](docs/LOCAL-KO-BUILD.md) with generated headers, symbol CRCs and the required BTF inputs. On native ARM64 Linux, set the paths below and use a fresh bundle directory.
3. **VMM** — The default build runs offline tests without networking. For the network build, install development files and static libraries for libslirp, GLib and PCRE2.

```sh
GUEST_DIR=/path/to/guest-arm64-4k
KDIR=/path/to/host/kernel-build
(cd "$GUEST_DIR" && sha256sum -c SHA256SUMS)
python3 tools/check-system-state.py . "$GUEST_DIR"
make -C loader/ko-hosted KDIR="$KDIR" GUEST_DIR="$GUEST_DIR" \
  LLVM=-18 W=1 BUNDLE_DIR="$PWD/bundle" bundle
(cd bundle && sha256sum -c SHA256SUMS)
make -B -C vmm LDFLAGS=-static check
# Optional network build
make -B -C vmm SLIRP=1 LDFLAGS=-static check
```

The build does not load a module. Passing offline checks cannot guarantee that a vendor kernel will accept the module or boot the guest.

## Android bundle layout

Run `./hosted start` inside `/data/local/tmp/hl/machine`. It checks the bundle, loads the module, and starts a background VMM with 512 MiB of guest RAM. The first console output signals boot progress. Use `./hosted console` to follow it. Keep `machine/` private to root. Supply a compatible ARM64 guest root filesystem with systemd and a serial login on `hvc0` separately.

| File | Contents |
|---|---|
| `machine/hosted` | Executable built from `vmm/hosted` |
| `machine/hosted_guest.ko` | Module from the verified bundle |
| `machine/input` | Binary concatenation of `Image`, `System.map` and `guest.dtb`, in that order, from `bundle/hosted-linux-guest/` |
| `machine/kernel` | Copy `bundle/kernel` for android14-6.1 or use the exact host `uname -r` |
| `machine/checksums` | From inside `machine/`, run `sha256sum hosted input hosted_guest.ko kernel ../rootfs.squashfs > checksums` after verifying the files |

## Further reading

- [VMM operation and tests (Chinese)](vmm/README.md) · [VirtIO data path](docs/HOSTED-VIRTIO.md)
- [Guest patch architecture](docs/GUEST-PATCH-ARCHITECTURE.md) · [KO runtime](docs/KO-RUNTIME-ARCHITECTURE.md)
- [Hostcall ABI](docs/HOSTED-ABI-MATRIX.md) · [State ownership](docs/HOSTED-STATE-MATRIX.md) · [Context switch contract](docs/SYSTEM-STATE-CONTRACT.md)
- [KVM/ARM64 coverage](docs/KVM-HOSTED-COVERAGE.md) · [Retired KPM implementation](docs/KPM-RUNTIME.md)
