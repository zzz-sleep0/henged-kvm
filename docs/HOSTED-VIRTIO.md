# Hosted VirtIO transport

The 1–8 vCPU profile supports the upstream Linux virtio-blk and virtio-net
drivers on a built-in bus. The transport uses Hosted calls and software
interrupts. It needs neither PCI nor MMIO traps. The loader, FDT, memory
layout and Android interrupt controller stay unchanged.

## Ownership and reset

| Owner | State |
|---|---|
| Guest | Linux VirtIO core, driver state, descriptor tables, available ring, buffers |
| Kernel backend | Registered eventfds, pending I/O exit, generation, RAM access and pending IRQs |
| VMM | Device configuration, feature negotiation, status, queue GPAs, queue cursors, used entries, disk file and libslirp state |

The VMM registers one eventfd for each attached endpoint before RUN. It
owns the block device model and optional Ethernet model, including their
feature masks, configuration bytes and queue counts. The KO keeps the fixed
Guest ABI slot numbers for routing.

The reference paths in Linux v7.4-rc5 are virt/kvm/kvm_main.c
(kvm_io_bus_read and kvm_io_bus_write), arch/arm64/kvm/mmio.c
(io_mem_abort and kvm_handle_mmio_return), and virt/kvm/eventfd.c
(ioeventfd_write). Hosted operations identify the slot and register operation
directly. No physical MMIO trap is required. A configuration access publishes
one HIO_VIO_EXIT and suspends the worker until the matching HIO_VIO_REPLY.
The VM file checks the sequence and slot before accepting a reply once.
The VMM and KO must both use HIO_VERSION 2. Management and device I/O share
/dev/hkvm. HIO_RUN carries the control sequence and a zero slot. Only the
VMM knows the image capacity. The KO exposes no root disk upload endpoint.

Reset disables DMA, invalidates the generation and clears pending interrupts
before RAM release. The next configuration access resets the VMM's device
state and network backend. Stale DMA or IRQ requests return ESTALE.
Closing the VM file stops the worker. Eventfd references are dropped once
both the VM file and worker have released the transport.

## Data path

Each split ring occupies one guest page with 128 descriptors and 16-byte used
ring alignment. The guest supplies the page GPA and queue number in BIND.
KICK signals the registered eventfd. The VMM polls it together with the VM file and sockets. Multiple kicks may coalesce. The
VMM reads the producer index before copying the chain, checks indices, flags,
cycles, directions and lengths, then performs the backend operation. The VMM
publishes used elements before used.idx and requests HIO_VIO_IRQ. The guest
dispatches vring_interrupt on a high-priority workqueue via the Hosted event
gate. Linux handles block completions and network NAPI.

The VMM accesses shared guest rings and payloads via HVI_READ and HVI_WRITE.
Each transfer is contained in one 4 KiB page. The KO checks the live slot and
generation and translates the GPA using the owning VM's RAM map under the
device lock. It stages user copies outside that lock. There is no userspace
mapping of host physical memory. A trusted VMM with a ready slot can access
any page of this VM. The interface provides no per-descriptor memory isolation.
The page copies and per-completion notifications leave room for optimization.

The backend currently supports direct split descriptors, one block queue, one
RX/TX pair, read-only or writable storage and IPv4 user networking. Packed rings, indirect
descriptors, hotplug and migration remain out of scope for
this profile. Both read-only SquashFS and writable ext4 use virtio-blk.
Virtio-net advertises VIRTIO_NET_F_MTU. The config and libslirp use the
same 1500-byte MTU. Completion counts in vmm.log span all device resets
within a VMM session. The queue cursors still reset with the generation.

## Block persistence

The Linux guest driver (drivers/block/virtio_blk.c) uses 512-byte sectors.
The VMM advertises VIRTIO_BLK_F_RO for read-only images. For a writable
image it takes an exclusive advisory lock, requires sector alignment and
offers VIRTIO_BLK_F_FLUSH. The VMM services IN and OUT synchronously in
queue order. FLUSH calls fdatasync before publishing completion. Without
negotiated FLUSH each successful modifying request is synchronized before
completion. A failed transfer or sync returns VIRTIO_BLK_S_IOERR. The KO has no image fd,
filesystem parser or cache policy.

Writable images also offer VIRTIO_BLK_F_DISCARD and VIRTIO_BLK_F_WRITE_ZEROES.
Each request carries one 16-byte range of up to 2048 sectors (1 MiB), even
when the range is split across descriptors or pages. The VMM validates
negotiation, direction, flags and capacity before modifying the image.
DISCARD is a hint. It punches holes while keeping the file size fixed and
can succeed without reclaiming space on unsupported filesystems. It provides
no secure erase guarantee. WRITE_ZEROES guarantees zero reads. With UNMAP
it may punch a hole, falling back to explicit zero writes when unavailable.
See the [VirtIO block device specification, section 5.2](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).

Patch 0044 initializes the guest wall clock before mounting ext4, using
TIME selector 1. A guest starting at the Unix epoch can leave deletion
timestamps close to zero that resemble orphan inode links to e2fsck.
Guest NTP adjustments affect only the guest. Deadlines use counter ticks.

A host stop or reset can discard dirty pages still in guest memory. Shut down
the guest before detaching its image.

## Regression

Build the paired image and module as in LOCAL-KO-BUILD.md. Use the matching
artifact for the revision of patch 0036. Run make -B -C vmm check with and
without SLIRP=1. The mock test covers split-ring wrap, invalid chains, generation
changes, cross-page buffers, disk bounds, writes, flush failures, sparse
fallback, discard and zero ranges, MTU negotiation and scattered network RX.

For the dedicated reset test, prepare a disposable VM through linux boot dry
without starting a VMM. Compile vmm/test-virtio-device.c with vmm/net.c and run it as the
exclusive VM owner. It starts the VM, resets during an outstanding read and
closes the file after verifying stale access rejection. Do not run this test
against a session whose temporary writes you want to keep.
