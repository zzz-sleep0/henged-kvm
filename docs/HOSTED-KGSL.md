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

The proxy nodes are root-only. Processes with access to the standard
`/dev/dma_heap/system` node can allocate without an Android buffer owner.
A launcher that owns Android buffers can also pass one inherited pixel fd per slot, in order. This option requires
**foreground** `run`. The background launcher returns before the VM exits,
so it cannot provide the required handoff. Each number must refer
to an actual open descriptor in the VMM process. Keep the native handles,
metadata and layout in the owner and wait for foreground VMM completion
before accessing the pixels again. Do not persist fd numbers in VM profiles.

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
  its own active memory budget of 128 MiB, including repeated imports.
* **Guest proxies.** The [Guest UAPI](../abi/hosted-dmabuf.h) supplies a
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

The VMM permits one active KGSL client at a time. It tracks BOs and contexts
by session. A failed copy back to Guest userspace rolls back the new BO.
Close reclaims remaining objects. Reset closes the client before Guest RAM
is repopulated and changes the token generation. The table remains owned
by the same VM until its VMM exits. A token is a scoped identifier and
provides no security boundary.

## Completion and display ownership

The Guest resolves an input sync file in its own kernel. The VMM waits for
the real KGSL timestamp on submission. If retirement cannot be confirmed,
the backend stops the session. A successful timestamp event returns a
completed Guest sync file. These operations are synchronous. The Guest and
Android reservation objects and fd tables remain separate.

GPU completion alone gives no permission to overwrite a buffer still held
by an Android consumer. This version requires exclusive handoff for the
whole VM run. A display path will need per-buffer ownership, sequence
numbers, Android release fences and damage history tied to each actual
buffer.

The Guest can display its own buffers on the standard VKMS primary plane.
The test uses atomic flips with plane input and CRTC output fences. This is
a separate path from the Android buffers, which are only used as offscreen
targets. VKMS cannot directly attach an Android proxy. A Guest DRM flip
does not deliver a frame to SurfaceFlinger. No KWin changes are needed to
exercise the kernel interfaces. The tests do not run a compositor.

## Verification

See the [real-device test](../tests/gpu/dmabuf/) for the build, ownership
checks and hardware-specific driver caveats. CI builds the Guest and both
Android KMI packages, compares the ABI headers, compiles the Guest test
and exercises VMM registration, reset, error and teardown paths. The
Android allocator and physical GPU checks run separately on a phone.
