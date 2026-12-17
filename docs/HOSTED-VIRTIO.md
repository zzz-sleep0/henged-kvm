# Hosted VirtIO transport

The single-vCPU profile supports the upstream Linux virtio-blk and virtio-net
drivers on a built-in bus. The transport uses Hosted calls and software
interrupts. It needs neither PCI nor MMIO traps. The loader, FDT, memory
layout and Android interrupt controller stay unchanged.

## Ownership and reset

| Owner | State |
|---|---|
| Guest | Linux VirtIO core, driver state, descriptor tables, available ring, buffers |
| Kernel backend | Attached slots, accepted features, status, queue GPAs, generation and pending events |
| VMM | Advertised device configuration, queue cursors, used entries, disk file and libslirp state |

The VMM submits HIO_VIO_ATTACH before RUN. Slot 0 holds device 2, a read-only
disk. Slot 1 optionally holds device 1, an Ethernet interface. Each attachment
lasts for the lifetime of the exclusive VM file. Slot configuration is immutable
after RUN. HOSTED_CALL_VIRTIO exposes the device ID, config bytes, features and
status. Accepting features requires VIRTIO_F_VERSION_1. The driver binds queues
after FEATURES_OK and enables data access with DRIVER_OK.

A per-slot reset increments the generation and clears queue bindings, features,
status and pending IRQs. A VM reset does this for all slots before RAM release.
The VMM receives a state snapshot and discards stale cursors and network state.
Completions and DMA with an older generation return ESTALE. Closing the VM file
requests a vCPU stop. The kernel does not wait on a disk request in this mode.

## Data path

Each split ring occupies one guest page with 128 descriptors and 16-byte used
ring alignment. The guest supplies the page GPA and queue number in BIND.
KICK sets a bit. Poll and read deliver coalesced HIO_VIO_STATE snapshots. The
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
without starting a VMM. Compile vmm/test-virtio-device.c and run it as the
exclusive VM owner. It starts the VM, resets during an outstanding read and
closes the file after verifying stale access rejection. Do not run this test
against a session whose temporary writes you want to keep.
