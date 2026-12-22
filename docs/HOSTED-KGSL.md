# Hosted KGSL and DMA-BUF

This experimental path lets a trusted ARM64 Guest use an Android Adreno GPU.
Use a matching Guest, kernel module and VMM from the same build. The hardware
and its driver stay under Android control. **Only run trusted code.** EL1
provides no hardware isolation, and the driver executes real GPU commands.

## First run

Acceleration is disabled by default. Use a compatible KGSL build of Mesa
inside the Guest, an Android host with 4 KiB pages and a working KGSL MMU.
For a foreground run from a verified machine directory with the KO loaded,
use the following command.

```sh
./hosted run --firmware input --disk ../rootfs.squashfs --gpu kgsl
```

| Launch options | Devices available in the Guest |
| --- | --- |
| `--gpu off` | Linux system DMA heap |
| `--gpu kgsl` | System heap and `/dev/kgsl-3d0` |
| `--gpu kgsl --dmabuf-fd N` | Both devices plus `/dev/hosted-dmabuf` for the supplied slots |
| Add `--display-fd N` to the foreground pool launch | The `hosted` DRM/KMS card manages the pool in place of the raw slot node |

The KGSL and raw slot nodes are root-only. Processes with access to the standard
`/dev/dma_heap/system` node can allocate without an Android buffer owner.
A launcher that owns Android buffers can also pass one inherited pixel fd per slot, in order. This option requires
**foreground** `run`. The background launcher returns before the VM exits,
so it cannot provide the required handoff. Each number must refer
to an actual open descriptor in the VMM process. Keep the native handles,
metadata and layout in the owner. Only the display protocol below permits
access during a run. Do not persist fd numbers in VM profiles.

## Who owns storage

[Patch 0048](../patches/0048-hosted-dmabuf.patch) adds the Guest proxy,
KGSL imports and Guest sync files.
[Patch 0049](../patches/0049-hosted-guest-dma-heap.patch) connects Linux
DMA-BUF attachments to the existing Guest memory path.

* **Guest allocations.** Linux provides the system heap. The KGSL frontend
  attaches to a local DMA-BUF, obtains a DMA mapping and retains both until
  the object is released. Its coherent virtual device has identity DMA
  addresses in Guest RAM. It rejects bounced, translated and incomplete
  mappings. The KO translates each page using this VM's RAM map. The VMM
  maps exactly the requested list under the allocation serial and requires
  write-back, IO-coherent KGSL memory. Guest clients may map their own heap
  fd and use `DMA_BUF_IOCTL_SYNC` around CPU access.
* **Android allocations.** The VMM holds an immutable table of exclusive,
  idle, read-write DMA-BUFs. It checks file type, device and inode identity,
  bounds and a snapshot of reservation fences before boot. The limit is 16
  slots, 32 MiB per buffer, 128 MiB total, in multiples of 4 KiB. KGSL has
  its own per-client active memory budget of 128 MiB, including repeated imports.
* **Offscreen proxies.** The [Guest UAPI](../abi/hosted-dmabuf.h) supplies a
  slot count through `HBUF_COUNT`. `HBUF_GET_FD` accepts a zero-based index
  and zero flags. It returns a close-on-exec reference to the same local
  Linux DMA-BUF for the life of this boot. Reopening the pool, `dup` and
  Guest Unix socket transfer preserve the file identity. A proxy supports
  size queries and a typed KGSL import. CPU access, mmap and general device
  DMA attachments are unsupported. No host PFNs or file numbers cross the
  kernel boundary. There is no image format or stride encoded in the slot.
* **Transport.** The KO advertises the optional buffer path only after
  `HIO_GPU_ATTACH` with `HIO_GPU_DMABUF`. The Guest queries size and token
  and verifies the local exporter before sending a token. The VMM resolves
  it to the original Android fd. The [message definitions](../abi/hosted-gpu.h)
  distinguish native command buffers from imported data. The VMM accepts
  top-level command buffers only from native allocations. It does not
  inspect GPU instructions or provide a GPU sandbox. All host control
  uses `/dev/hkvm`. The [VirtIO transport](HOSTED-VIRTIO.md) is unchanged.

With --display-app, the VMM supports up to twelve independent KGSL client processes with 128 MiB per client. Other modes use one client. The VMM tracks BOs and contexts
by session. A failed copy back to Guest userspace rolls back the new BO.
Close reclaims remaining objects. Reset closes the client before Guest RAM
is repopulated and changes the token generation. The table remains owned
by the same VM until its VMM exits. A token is a scoped identifier and
provides no security boundary.

## Completion and display ownership

The Guest resolves an input sync file in its own kernel. With the
[shared KGSL ring](HOSTED-KGSL-TRUSTED-PASSTHROUGH.md), a submission returns
its real host timestamp as soon as KGSL accepts it. The VMM confirms retirement
at explicit waits, before releasing storage and at display handoff. A failed
retirement barrier stops the session. The Guest can satisfy a repeated
wait from an exact completion on the same open file and context. A pending
latest timestamp can export a Guest sync file that signals asynchronously.
The synchronous fallback returns a signaled fence only after completion.
The Guest and Android reservation objects and fd tables remain separate.

GPU completion alone gives no permission to overwrite a buffer still held
by Android. Without a display socket the owner waits for VMM exit before
accessing the pixels. The original guest-only VKMS path remains available.
VKMS cannot attach a proxy that has no Guest page list.

### Optional Hosted KMS output

[Patch 0050](../patches/0050-hosted-scanout.patch) registers a separate DRM
card named `hosted` only when the Android owner has explicitly supplied a
display socket. Discover the card by driver name. The card number may vary.
It has one fixed mode, one opaque primary and no cursor or overlay plane.
All buffers must share the same dimensions and pitch. Use a linear
XRGB8888 or ARGB8888 framebuffer with zero offset. Only the VM's own
proxies are eligible. A renderer can import them via PRIME, use AddFB2 and
flip them with the same atomic KMS interfaces used on other DRM devices.
The GEM object retains the original DMA-BUF and its Guest reservation
object even after the importing handle is closed.

[Patch 0051](../patches/0051-hosted-scanout-allocation.patch) puts the
display pool behind a single allocation interface. In display mode the
raw slot device is absent. An authenticated DRM client allocates a GEM
handle using [DRM_IOCTL_HOSTED_CREATE](../abi/hosted-drm.h) or lets the
[Guest GBM backend](../guest/gbm/) do this for standard scanout BOs and
EGL window surfaces. Only the final DMA-BUF release makes that storage
available for another allocation. A pending KMS flip retains the old
framebuffer until retirement. Ordinary offscreen Guest allocations
continue to use the existing DRI path.

The test launcher passes `vkms.create_default_dev=0` in display mode so
the Hosted card is the only KMS output. This is optional. Without the
argument the Linux test driver may also provide a virtual card.

The owner creates a connected `AF_UNIX` `SOCK_SEQPACKET` socket pair and
queues an [HD_HELLO](../abi/hosted-display.h) before exec. Pass the VMM
endpoint as `--display-fd N` with at least two `--dmabuf-fd` arguments.
The owner keeps the other endpoint and the complete native handles.
It must validate that the gralloc allocation really uses linear BGRA8888
with one pixel plane. File size alone cannot establish the layout.
The broker reads the default Android display mode at startup. `HD_HELLO`
uses the token field for the rounded refresh rate in Hz. The VMM returns
it in `HGPU_DISPLAY_INFO.value`. Both ends accept 24 through 240 Hz and
zero for the legacy 60 Hz default. This is a mode selected at boot.

1. The DRM helpers wait for the producer's input fence before the commit
   tail sends the actual framebuffer token. Test-only commits never send
   frames. A repeated assignment of the current buffer keeps it on screen.
2. The VMM sends `HD_PRESENT` with a strictly increasing serial and the
   boot-scoped token. Zero denotes a blank. The Android owner presents
   that AHardwareBuffer and sends `HD_LATCH` for this exact pair.
3. The owner sends `HD_RELEASE` for the old presentation, including its
   original serial. Either callback may arrive first. A valid fence travels
   as one SCM_RIGHTS descriptor with `HD_FENCE`. A reply without a fence
   asserts that the corresponding operation is complete.
4. The VMM checks sync_file status. KMS signals the page-flip event and
   output fence only after the new latch and the previous release succeed.
   The new front remains reserved until its own release. A later blank
   retires it. On reboot the VMM drains the old epoch before reusing the table.
5. When SurfaceFlinger reports a positive latch time and a present fence
   for a nonblank frame, the broker marks the latch with `HD_POST_LATCH`.
   Once the old buffer is free the Guest can start rendering while that
   presentation is pending. The VMM keeps at most one such fence, checks
   it on input and display polls and requires it to succeed before the next
   flip completes. Its original deadline still applies. First frames,
   blanks and unmarked replies wait for their fences synchronously.

A nonblocking commit can overlap a draw to a free third buffer. If the
producer runs out of free buffers it must wait. No slot order is assumed.
The Guest polls completion in the commit worker. Each poll returns to
the Guest, freeing the host exit path to serve other vCPUs. The DRM virtual
vblank timer from [patch 0052](../patches/0052-hosted-vblank.patch) uses
the [negotiated refresh rate](../patches/0063-hosted-display-refresh.patch)
for wait requests, flip sequence numbers and timestamps. These are Guest
times. A modeset arms the event
after enabling the CRTC so it gets the first valid timestamp. An ordinary
flip can complete on a tick that elapsed while waiting for Android.
The timer alone cannot authorize buffer reuse. The VMM stops the
VM on lost ownership, an invalid fence or an unconfirmed flip after four
seconds. A reset has a separate two-second drain budget. On failure,
discard the pool and allow Android to drop its references.

The [Android consumer](../vmm/android/surface.c) uses
[SurfaceControl per-buffer release callbacks](https://developer.android.com/ndk/reference/group/native-activity#asurfacetransaction_setbufferwithrelease)
on API 36 and newer. It submits the same AHB without a staging image, CPU
pixel transfer or Hosted GPU blit. Android may still perform normal system
composition. The caller supplies a parent surface and controls placement.

This is a cooperative interface. KMS clients must respect completion and
preserve damage history per actual buffer. An existing writable GPU mapping
cannot be revoked by a KMS event. The driver does not parse renderer
command streams. Producers can choose any free buffer, including through
the normal GBM window swapchain.
Arbitrary GBM allocations on the Guest system heap cannot be scanned out
by the Hosted card. The tests do not start a desktop compositor.

## Verification

See the [real-device test](../tests/gpu/dmabuf/) for the build, ownership
checks and hardware-specific driver caveats. CI builds the Guest and both
Android KMI packages, compares the ABI headers, compiles the Guest test
and exercises VMM registration, reset, error and teardown paths. The
Android allocator and physical GPU checks run separately on a phone.
