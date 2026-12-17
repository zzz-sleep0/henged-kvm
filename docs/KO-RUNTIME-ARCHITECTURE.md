# KO Runtime Architecture

Status: current KO runtime implementation notes. The entry/switch runtime,
hostcall dispatcher, memory provider and Linux boot path are implemented in
`loader/ko-hosted`; the legacy KPM is retired and is not an active
dependency. The bring-up plan below is retained as design history.

## Goal and operating model

Run the patched ARM64 Linux guest from a standard Android/GKI module, without
QEMU or EL2. The host and guest execute at EL1 on the same CPU. This is a
cooperative, trusted-guest design, not a security boundary. A guest that never
returns through a hostcall can stall the pinned host worker. A faulty guest
can still damage shared EL1 state or host memory if its mappings are wrong.

Keep the current 4 KiB guest page size and 39-bit VA configuration. Each
vCPU runs on a distinct online host CPU selected at startup. The host owns
physical IRQs.

## Components

1. **Control and lifecycle** — /dev/hkvm serializes management requests.
   The primary worker runs on the host CPU assigned to vCPU 0 and queues
   secondary workers on their assigned CPUs. Guest entry occurs in workers.
2. **Artifact verifier** — retain the paired Image, System.map, and DTB
   validation and immutable firmware references already implemented by the
   KO.
3. **Memory provider** — own every page for the entire guest lifetime and
   provide allocation, release, range enumeration, and GPA/HPA conversion.
   The provider contract must say which addresses are guest-visible and which
   are host physical addresses.
4. **Bootstrap and address-space builder** — build the guest root, image and
   DTB mappings, plus the shared switch-stub mapping. Validate each mapping by
   walking the built tables before entry.
5. **EL1 runtime** — implemented in `switch.S` and `runtime.c`. It saves host
   state, enters the guest, routes hostcalls and guest faults back to the
   worker, and restores host state before host C code runs.
6. **ABI dispatcher and ledger** — preserve the existing shared ABI and record
   every accepted or rejected hostcall. Unimplemented calls must fail closed.

The target lifecycle is idle → staged → populated → tables_ready → running →
exited/failed → reaped. Pages and firmware remain owned until the guest has
fully returned and the worker has completed teardown. Cancellation is
cooperative and takes effect at the next hostcall.

## Memory model and the XNU mode4 reference

The current hosted_map is a software GPA/HPA index. It helps the loader copy
bytes to scattered pages. The CPU page-table walker does not consult that
index. The KO currently allocates order-0 pages, while the DTB and hosted Linux
boot patch describe/check parts of the image and RAM as contiguous. Those
pieces cannot be connected to the old switch path without choosing and
implementing a physical-address model.

The useful mode4 lesson from xnuDroid is the scope of the address-translation
contract. Its source allocates 16 KiB XNU chunks, keeps a special bootstrap
window and separately allocated page tables, then maps chunk backing with 4 KiB
L3 entries. The patch carries GPA/HPA conversion through XNU page-table,
physical-address, and TTBR paths. The 16 KiB chunk size matches that XNU
configuration. It does not imply that this Linux guest should use 16 KiB
pages. Here a guest 4 KiB page can map to one host 4 KiB page, provided the
Linux guest's early boot and memory-management paths honor that mapping.

For the sparse-memory target, retain a contiguous logical guest-physical range
and make the mapping contract explicit:

- Linux code uses guest physical addresses (GPA) for its own memory model.
- Hardware page-table descriptors and TTBR roots must contain host physical
  addresses (HPA), because there is no stage-2 translation.
- Guest code that reads a hardware descriptor or converts an address back to
  a page/PFN must recover the corresponding GPA consistently.
- The shared mapping must cover the guest image, page-table pages, DTB, direct
  map, and every usable guest RAM page. A loader-only copy helper is not
  sufficient.

This is the recommended direction because it matches the existing software
index and the useful mode4 pattern. Before coding the Linux conversion layer,
audit all arm64 early-boot paths that create, walk, install, or reverse
translations. In particular, cover the early identity map, linear map,
page-table allocator, __pa/__va, PFN conversions, memblock registration,
and the hosted TTBR handoff. Keep device/DMA paths disabled until their address
semantics are designed.

Use an explicitly reserved contiguous region matching the existing 160 MiB
bring-up configuration for the first KO entry milestone. It can reproduce
the existing image/DTB/table layout without pretending that scatter-memory
work is complete. The platform-specific source of that reservation is still
to be selected. Do not make a 2 GiB boot-time reservation the default
architecture. After the contiguous path works, expose scattered 4 KiB pages
through the audited GPA/HPA contract.

## Ownership and switch invariants

- The host owns its TTBRs, VBAR, per-CPU state, host stacks, real IRQ/GIC
  state, and module lifetime.
- The guest owns only its private page tables, guest RAM, guest stack, and
  guest execution state. Guest physical interrupts remain masked.
- The switch stub and its save area have identical VA-to-HPA mappings in both
  address spaces and remain mapped throughout every switch.
- Save and restore the host and guest TTBR, VBAR, SP, SP_EL0, TPIDR registers,
  DAIF policy, and the EL1 control/exception registers identified in
  SYSTEM-STATE-CONTRACT.md. Keep assembly offsets mechanically checked
  against the C state structure.
- Hostcall handlers run only on the pinned worker stack, after host mappings
  and host per-CPU state are restored. The initial ABI is synchronous and
  non-reentrant.
- Guest code is trusted. EL1 switching alone cannot protect the host from a
  malicious or irrecoverably wedged guest.

## Implementation sequence and gates

### A. Freeze the address contract

Write tests for 4 KiB GPA-to-HPA and HPA-to-GPA conversion, page offsets,
duplicate pages, unmapped addresses, capacity limits, and reverse-index
collisions. Document which addresses are stored in DTB fields, page-table
entries, TTBR roots, and Linux PFNs. Do not enable run yet.

### B. Bring up the KO runtime with contiguous memory

Add a memory-provider interface and use a device-reserved contiguous region
for the first runtime test. The KO trampoline and state save are implemented
using standard kernel APIs and the KO worker lifecycle. Preserve check,
verify, stage, populate, and release behavior. The first executable test
should enter a tiny probe, exchange HELLO, and return with EXIT.

**Gate:** repeated entry/exit leaves host TTBR, VBAR, stack, per-CPU state,
and IRQ behavior intact. Cancellation, fault reporting, and module unload
must not free guest pages while guest execution is active.

### C. Boot the existing 4 KiB guest on the contiguous provider

Use the existing guest ABI and boot checkpoints. Advance from the early
mapping probe through memory initialization and rest_init, then to selected
initcall levels. Keep the guest single-core and use only supported hostcalls.

**Gate:** the guest reaches each checkpoint and exits on command or a defined
failure path. Save a ledger and mapping walk for every failure.

### D. Add sparse 4 KiB backing

Extend the provider to publish guest-visible GPA pages backed by scattered
host pages. Integrate conversion into the Guest's audited early and runtime
page-table paths. Populate/validate the DTB and boot maps under the same
contract. Test first with a small sparse set, then let Linux memblock and the
page allocator consume the full configured range.

**Gate:** every installed table page and leaf resolves to an owned HPA; every
Guest PFN resolves back to its GPA; page allocator tests touch all extents
without touching unowned host memory.

### E. Add cooperative runtime services

Enable the already-defined hostcall semantics incrementally: yield/stop,
monotonic time, timer deadlines, and guest fault/exit reporting. Do not add
guest physical IRQ forwarding, SMP, or userspace until the single-CPU path is
stable.

## Current code map

- loader/ko-hosted/main.c and control.h implement preflight, upload/stage,
  populate, control/status and Linux boot.
- loader/ko-hosted/switch.S and runtime.c implement the EL1 entry/switch,
  page-table validation, hostcall dispatch, VHW/ledger and boot lifecycle.
- loader/ko-hosted/ram.h, populate.h, and abi/hosted-memory.h implement
  page allocation, file population, and software address indexing.
- patches/0008-hosted-boot-memory.patch and the 4K memory patches implement
  the guest side of the image/RAM/page-table address contract.
- loader/kpm-hosted is retained as retired historical reference only.
- The xnuDroid reference points worth studying are noGPL/src/xnu_boot.c,
  noGPL/src/xnu_main.c, src/core/fki_mem.c, and
  patches/0002-linux64-add-16k-chunked-ram.patch.
