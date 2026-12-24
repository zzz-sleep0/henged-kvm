# henged-kvm

English · [简体中文](README.zh-CN.md)

## vTEE v10 · event model

Current development focuses on [vTEE](tests/vtee/README.md), an independent C11 model of virtual machine events. It has no dependency on the kernel execution backend. It models time, interrupts, console input, device policy, up to eight logical CPU endpoints per group and recovery after inconsistent state. The tests compare selected behaviors against Hosted Linux v0.3.0.

Run `make -C tests/vtee CC=clang check` for local tests without a VM. The separate QMP test uses a diskless QEMU TCG instance. Neither test demonstrates native guest execution or hardware-enforced isolation. vTEE is a project name and carries no TEE security certification.

[Architecture and evidence (中文)](docs/VTEE-ARCHITECTURE.zh-CN.md) · [42-patch audit (中文)](docs/VTEE-HOSTED-AUDIT.zh-CN.md)

## Historical kernel backend

Run a stock AArch64 VM on an Android ARM64 test device without usable EL2. The `henged_kvm.ko` module registers `/dev/kvm` and provides a subset of the ARM64 KVM API. Stock QEMU owns guest RAM, firmware, serial ports, PCI, storage and networking. Henge translates reachable entry blocks and decodes later code on demand, including the OS that GRUB decompresses and programs loaded by Linux.

**Use trusted images on a test device.** The vCPU is a software implementation. KVM enabled in QMP confirms the selected API. It does not establish hardware acceleration, arbitrary guest compatibility or isolation against malicious guests. This implementation supports one vCPU, a 4 KiB stage 1 granule and a subset of A64 and FP/SIMD. Booting a full OS can take many minutes.

## Boot a distribution

Follow the [Alpine QCOW2 instructions](docs/ALPINE-QCOW2.md) for an ARM64 virtual machine from Linux Containers. They cover EDK2, GRUB, a writable overlay, a serial console and repeatable cold boots. No guest kernel build is needed.

## Build and test

Use a configured ARM64 kernel output tree with matching Module.symvers and LLVM tools. Select the host KMI independently from the guest. The release workflow pins the two DDK images for android14-6.1 and android15-6.6. The latter has offline build validation only on the current test setup.

~~~sh
make CC=clang check efi
make check-unicorn
make ko KDIR=/path/to/gki-output KMI=android14-6.1
make -C loader/ko-hosted verify-prebuilt KDIR=/path/to/gki-output KMI=android14-6.1
~~~

The portable tests use Clang, LLVM, LLD, dtc and Python. Differential tests require Unicorn C headers and the library. The Termux package can be assembled with `make termux KO61=/path/61.ko KO66=/path/66.ko`. It contains both modules and a KMI selector, `henged-kvm ko-path`. The previous cooperative guest patches, private device ABI and bundled VMM have been retired. The device models under `tests/offline/` are test fixtures only.

Live checks require a matching module already loaded, CAP_SYS_ADMIN and no preexisting KVM implementation. The module checks permissions internally even if Android ueventd gives the device a permissive mode. It checks the VM creator's address space on subsequent operations. Do not force module loading or replace another KVM device.

* `make check-kvm` exercises VM and vCPU file descriptors, register access, memory slots, interrupt routing, eventfds, ITS and cancellation.
* `make check-qemu IMAGE=/path/Image BIOS=/path/edk2` boots a small PID 1 fixture directly and through a disposable EFI disk. Use `EFI_DTB=1` for a GKI guest without ACPI.
* `make check-lxc QCOW2=/path/disk.qcow2 BIOS=/path/edk2 LOGS=/path/new-state ROUNDS=2` boots a preinstalled Alpine VM, requests ACPI shutdown at the login prompt and checks the overlay. This runs no credentials through the test.

## Execution boundary

Each block contains up to 16 data operations. No executable host mapping is made from guest bytes. Fetch checks permissions and revalidates the shared snapshot before following a cached edge. Software page walks resolve to an IPA and then a QEMU memory slot. Host pins are temporary. The vCPU maintains separate architectural state for the guest, including control registers, exceptions, timers and interrupt state. Unimplemented operations exit to QEMU with diagnostics. The module provides no live migration interface or long-term MMU notifier protocol.

[Isolation checklist in Chinese](docs/KVM-STATE.zh-CN.md) · [Henge attribution](loader/ko-hosted/henge/UPSTREAM) · [License](COPYING)
