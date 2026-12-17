# Hosted VirtIO transport

The single-vCPU profile supports the upstream Linux virtio-blk and virtio-net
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
owns the read-only disk model and optional Ethernet model, including their
feature masks, configuration bytes and queue counts. The KO keeps the fixed
Guest ABI slot numbers for routing and for excluding the old transports.

The reference paths in Linux v7.4-rc5 are virt/kvm/kvm_main.c
(kvm_io_bus_read and kvm_io_bus_write), arch/arm64/kvm/mmio.c
(io_mem_abort and kvm_handle_mmio_return), and virt/kvm/eventfd.c
(ioeventfd_write). Hosted operations identify the slot and register operation
directly. No physical MMIO trap is required. A configuration access publishes
one HIO_VIO_EXIT and suspends the worker until the matching HIO_VIO_REPLY.
The VM file checks the sequence and slot before accepting a reply once.
The VMM must match the KO version because the old attach payload and
state snapshot protocol have been retired.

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
RX/TX pair, read-only storage and IPv4 user networking. Packed rings, indirect
descriptors, writable storage, hotplug and migration remain out of scope for
this profile. The legacy disk and network transports remain selectable at boot.

## Regression

Build the paired image and module as in LOCAL-KO-BUILD.md. Use the matching
artifact for the revision of patch 0036. Run make -B -C vmm check with and
without SLIRP=1. The mock test covers split-ring wrap, invalid chains, generation
changes, cross-page buffers, disk bounds and scattered network RX.

For the dedicated reset test, prepare a disposable VM through linux boot dry
without starting a VMM. Compile vmm/test-virtio-device.c with vmm/net.c and run it as the
exclusive VM owner. It starts the VM, resets during an outstanding read and
closes the file after verifying stale access rejection. Do not run this test
against a session whose temporary writes you want to keep.
