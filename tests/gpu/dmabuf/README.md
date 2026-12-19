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
| Hosted KMS with three Android slots | An atomic modeset must return a nonzero sequence and a fresh monotonic timestamp. Eleven subsequent flips exercise both rotation directions. Android holds each old frame for 80 ms and checks all its pixels again before returning an EGL native fence. The Guest checks the output fence, flip event, framebuffer identity and the ability to finish a draw on a free third buffer. |
| Standard EGL window | Mesa picks the buffers. The Guest swaps 60 times, waits for 59 page-flip events with increasing DRM sequences and timestamps, then blanks the display. Android checks four color samples per frame. |
| Optional SurfaceFlinger | The same Guest submits to a short-lived 320×180 Android layer. Native presentation and buffer-release callbacks return the actual fences. This run makes no pixel readback. |

Each six-slot batch covers 5,529,600 pixels at 1280×720. Three fixed framebuffer
objects rotate over six images in different orders. Scissored triangles
identify the draw order and slot. A fourth band must preserve the initial
pixels. The Guest exports a native EGL fence for each batch. Each VKMS
atomic flip consumes that fence and returns a separate CRTC fence and
page flip event. The input fence already covers a completed batch. These
six-slot checks establish identity and completion. The separate three-slot
run compares 22,118,400 pixels while the Guest is running. Its overlap
count measures draws completed during display backpressure. It does not
measure parallel execution of GPU commands.

An Android proxy must reject direct VKMS attachment and Guest CPU mapping.
The test also checks invalid descriptors and flags, failed copyout rollback,
`dup`, `SCM_RIGHTS`, post-close references and reset. A proxy has no fake
Guest physical pages. Display runs use GBM ABI v1 to allocate scanout
BOs on the Hosted DRM card. A separate lifetime test holds a PRIME fd,
then a framebuffer, across GEM handle closure. Neither may be reused until
released. These are DRM and EGL tests. They do not launch a desktop
compositor.

## Build on ARM64 Linux

Use a glibc system with a C compiler, pkg-config, libdrm, EGL, GLES and GBM
development headers, binutils and squashfs-tools. Use a signed or otherwise
verified matching `hosted-machine-<KMI>` CI archive from this branch. The
Guest kernel comes from CI. These commands build the [GBM backend](../../../guest/gbm/),
test programs and the disposable disk.

```sh
make -C guest/gbm check
make -C tests/gpu dmabuf-test
aarch64-linux-android35-clang -std=gnu11 -O2 -Wall -Wextra -Werror \
  tests/gpu/dmabuf/android.c -landroid -ldl -lEGL -lGLESv2 -o owner
HBUF_RUNTIME_LIBDIR=/path/to/runtime/usr/lib \
  tests/gpu/dmabuf/make-image.sh /path/to/mesa/usr/lib \
    /path/to/libvulkan_freedreno.so ./hbuf-disk
```

Put the Android NDK toolchain on PATH for the Android owner build. Use a KGSL
Mesa build with GBM, Freedreno, Zink and external-memory support. Supply
the matching runtime directory containing the dynamic linker, libc, Vulkan
loader and dependencies. Debian-based layouts commonly use
`usr/lib/aarch64-linux-gnu`. The script records hashes in
`/etc/driver.sha256` inside the new disk.

### Optional SurfaceFlinger companion

For a visible test, also run `tests/gpu/dmabuf/build-surface.sh` with the
API 36 NDK toolchain and smali 2.5.2 on PATH. This builds a small DEX entry
point for `app_process` and a JNI library. It installs no APK. Include
both `HostedSurface.dex` and `libhosted_surface.so` in the machine directory
and its checksum list below. Make both files read-only on Android. Only run
`sh check-android.sh --surface` with permission to briefly show a layer on
an awake API 36+ device. The default run is offscreen.

The Android owner hands complete AHardwareBuffer handles to the consumer
before handing the socket to the VMM. The visible run spaces test
transactions by 80 ms for observation. Only the test controls the expected
order and pacing. The reusable [NDK consumer](../../../vmm/android/surface.h)
can instead use a parent supplied by an app and has no sleeps or frame
sequence assumptions. Android chooses the final composition path.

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
# Set WITH_SURFACE=1 only for the optional visible check.
if [ "${WITH_SURFACE:-0}" = 1 ]; then
    cp HostedSurface.dex libhosted_surface.so hbuf-test/machine/
    chmod 400 hbuf-test/machine/HostedSurface.dex hbuf-test/machine/libhosted_surface.so
fi
cd hbuf-test
chmod 700 machine/hosted machine/owner
(cd machine && sha256sum * > ../manifest && mv ../manifest SHA256SUMS)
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

Inspect `machine/{off,kgsl,pool,display,window}.console`, their matching `.log` files and
`machine/pool.gpu.log`. Require the final PASS marker, equal nonzero
submission and retirement counts, balanced import and release counts and
no new GPU fault. The optional run also writes `machine/surface.console`
and `machine/surface.log`. Check that 12 latches and 12 releases completed
with no stale replies or broken ownership. The system heap path and Android path have separate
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

### Live preview

The API 36+ companion also supports `./owner live` in a verified machine
directory with the matching module loaded and a trusted, disposable
`../rootfs.squashfs`. This foreground command boots the VM. Use media which
starts a DRM producer and shuts down on its own. The regular fixture uses
deliberately delayed releases and is unsuitable for live preview.

The owner still allocates three 1280×720 buffers. The 320×180 preview
accepts the producer's frame order and stays idle between updates without
a fixed frame count or artificial delay. A clean exit requires a final
blank and socket closure. Check for `AHB-LIVE-PASS`, `SurfaceFlinger PASS`
and balanced nonzero latched and retired counts. The companion uses
app_process and has no touch input or installed APK dependency.

### VDRM Consumer SurfaceView experiment

For a disposable test installation of com.vdrm.consumer 0.6.0 on API 36+
build the display-only JNI library from the repository root.

```sh
aarch64-linux-android36-clang -O2 -fPIC -shared -Wl,-z,defs,-z,max-page-size=16384 \
  vmm/android/vdrm-view.c vmm/android/surface.c -landroid -o libvdrm_consumer.so
```

This replaces the original JNI implementation for the duration of a test.
Keep the original library and restore it afterwards. Input and audio are
inactive. Open the activity, wait for orientation to settle and run
`./owner app UID` as root with the verified app UID from Android's package
manager. Use the same trusted media and machine setup as live preview.
The app checks the peer is root and the owner checks the peer UID before
sharing handles. No app_process or overlay is needed. The app fits the
1280×720 picture to the SurfaceView without stretching.

The listener and stream belong to the Android process. Pausing or
destroying the activity detaches its surface. While detached the receiver
acknowledges new frames without posting them. A frame previously given to
SurfaceFlinger still requires its actual release callback. The latest
headless frame stays reserved until the next flip. On resume, the new
surface can display it even if the producer has stopped drawing.

To test, use a long-running Wayland client. Return to Home for three
seconds and reopen the app, then repeat after finishing the activity.
Check the VMM PID and boot count, the new visible Hosted primary layer,
and the final latch and retirement counts. Headless latches do not imply
physical presentation. Killing or freezing the process is outside this
contract and may stop the VM. Use only disposable media.
