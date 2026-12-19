# Guest DMA-BUF and Android buffer checks

Run these tests on a dedicated, idle ARM64 KGSL machine. They boot disposable
Guests and execute real Adreno work. Use only a trusted kernel, drivers and
test bundle. See [the lifetime contract](../../../docs/HOSTED-KGSL.md) for
the optional VM table, synchronization rules and limits.

## What is measured

Each run uses eight vCPUs, 1024 MiB RAM and a read-only SquashFS disk.
The Guest shuts down after each check. No installed rootfs is used.

| Run | Expected evidence |
| --- | --- |
| GPU disabled | The Linux system heap allocates and synchronizes CPU mappings. Both KGSL and the Android slot device are absent. |
| KGSL only | Freedreno and Zink each create one linear GBM buffer and five direct heap allocations. Each set passes GBM re-export, EGL drawing, a VKMS modeset and five atomic flips. A second DRM client gets the actual active FB, exports it through PRIME and checks inode identity and every pixel. |
| KGSL with six Android slots | A reset with a live import and a deliberate close test reclaim BOs. Both drivers render into the same six buffers. The Android owner verifies the original AHBs through EGL and CPU locks after VMM exit. |

Each batch covers 5,529,600 pixels at 1280×720. Three fixed framebuffer
objects rotate over six images in different orders. Scissored triangles
identify the draw order and slot. A fourth band must preserve the initial
pixels. The Guest exports a native EGL fence for each batch. Each VKMS
atomic flip consumes that fence and returns a separate CRTC fence and
page flip event. The input fence already covers a completed batch. These
checks establish identity and completion, without measuring asynchronous
GPU overlap or SurfaceFlinger release latency.

An Android proxy must reject direct VKMS attachment and Guest CPU mapping.
The test also checks invalid descriptors and flags, failed copyout rollback,
`dup`, `SCM_RIGHTS`, post-close references and reset. A proxy has no fake
Guest physical pages. Streaming frames to a window and running KWin are
outside this test.

## Build on ARM64 Linux

Use a glibc system with a C compiler, pkg-config, libdrm, EGL, GLES and GBM
development headers, binutils and squashfs-tools. Use a signed or otherwise
verified matching `hosted-machine-<KMI>` CI archive from this branch. The
Guest kernel comes from CI. These commands build only test programs and
the disposable disk.

```sh
make -C tests/gpu dmabuf-test
aarch64-linux-android35-clang -std=gnu11 -O2 -Wall -Wextra -Werror \
  tests/gpu/dmabuf/android.c -landroid -ldl -lEGL -lGLESv2 -o owner
HBUF_RUNTIME_LIBDIR=/path/to/runtime/usr/lib \
  tests/gpu/dmabuf/make-image.sh /path/to/mesa/usr/lib \
    /path/to/libvulkan_freedreno.so ./hbuf-disk
```

Put the Android NDK toolchain on PATH for the second command. Use a KGSL
Mesa build with GBM, Freedreno, Zink and external-memory support. Supply
the matching runtime directory containing the dynamic linker, libc, Vulkan
loader and dependencies. Debian-based layouts commonly use
`usr/lib/aarch64-linux-gnu`. The script records hashes in
`/etc/driver.sha256` inside the new disk.

## Package and run

In a clean directory, verify the machine archive against the CI digest,
then extract it. These commands assume the extracted directory is
`./machine` and the previous outputs are in the current directory.

```sh
set -eu
umask 077
(cd machine && sha256sum -c SHA256SUMS)
(cd hbuf-disk && sha256sum -c SHA256SUMS)
mkdir -m 700 hbuf-test hbuf-test/machine
cp machine/hosted machine/input machine/kernel machine/hosted_guest.ko owner hbuf-test/machine/
cp tests/gpu/dmabuf/check-android.sh hbuf-disk/rootfs.squashfs hbuf-test/
cd hbuf-test
chmod 700 machine/hosted machine/owner
(cd machine && sha256sum hosted input kernel hosted_guest.ko owner > SHA256SUMS)
sha256sum machine/SHA256SUMS check-android.sh rootfs.squashfs > SHA256SUMS
tar -cf ../hbuf-test.tar machine check-android.sh rootfs.squashfs SHA256SUMS
sha256sum ../hbuf-test.tar
```

Copy the archive to an empty private directory owned by root on the phone,
mode 0700. Verify its digest there before unpacking. Stop any Guest and
close its console. In that directory, as root, run the following commands.

```sh
tar -xf hbuf-test.tar
sh check-android.sh
```

The script checks the allocator, Android readback and rejection of detached
launches before switching modules. It refuses unknown or busy modules. If
the installed Hosted Linux module owns the idle KO, it unloads that KO and
restores it on normal exit or test failure. Check for `RESTORED original KO`
in that case. It never forces unload of a busy module. A host crash or
power loss would interrupt cleanup.

Inspect `machine/{off,kgsl,pool}.console`, their matching `.log` files and
`machine/pool.gpu.log`. Require the final PASS marker, equal nonzero
submission and retirement counts, balanced import and release counts and
no new GPU fault. The system heap path and Android path have separate
counters. The Android path requires two boots.

## Tested hardware and driver limits

The Android fixture expects an Adreno GPU, 4 KiB pages, and a two-fd vendor
handle with a linear BGRA8888 pixel plane in the first fd, stride 5120 and
size 3,686,400 bytes. The metadata fd and native handles stay in the owner.
This layout and the platform handle accessor are device-specific. Other
gralloc layouts require a matching allocator. They must never be guessed
by the VMM.

On the Adreno 750 test phone, an unmodified Arch Turnip build produced a
KGSL `CP: AHB bus error` even though the pixel test passed. That diagnostic
refers to GPU register access. A similar diagnostic was observed outside
the VM. For the 720p tests we used lfdevs Mesa Gallium builds for Arch and
Ubuntu with a separate Turnip build based on
`ed643fde99e224bdc559572fade9878c8e0d2453` and A7xx render-backend setup
restricted to the BR thread. Its SHA-256 was
`5443556dd72c0794580cbc067ab9351671fdf30cbd4574fb5ba7548dbb06a46c`.
The images still logged a Freedreno `invalid param id: 14` diagnostic, and
the Ubuntu loader logged device information warnings. Check the actual
renderer, retirement counts, pixels and host log together. Do not treat a
matching image alone as evidence of a clean GPU run.
