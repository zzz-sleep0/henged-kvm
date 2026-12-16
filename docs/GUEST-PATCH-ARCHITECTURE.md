# Hosted ARM64 Guest Patch Architecture

Status: current Guest Linux patch architecture. The active runtime is the
KO loader under `loader/ko-hosted`; the guest kernel patch series is applied
by the CI build on top of Linux v7.4-rc5. This describes the kernel-side
direction and patch layers.

> Patch numbers in this document predate the 2026-12-16 consolidation. The
> final series is low-level adaptation 0001-0028 plus integrated patches
> 0029 (execution-flow traps) and 0030 (hardware state); legacy 0041 is 0029
> and the old time/IRQ/GIC/CPU-state patches are consolidated into 0030.
> See `docs/PATCH-SERIES.md` for the mapping.

## The kernel-side goal

Build a first-class ARM64 hosted personality. Keep Linux general kernel
facilities, including its scheduler, memory management, VFS, initcalls, and
clockevent framework. Replace ARM64 paths that assume exclusive ownership of
the CPU or platform with a small hosted machine layer and one versioned
hostcall ABI.

The guest runs as a cooperative single vCPU at EL1 beside the Android/GKI
host. It owns its Linux execution state and private memory. The host owns real
interrupts, timers, CPU lifecycle, and device hardware. A guest operation that
would affect those host resources becomes an explicit hostcall. There is no
EL2 isolation, so this design is for a trusted guest. The loader now owns
physical VBAR and forwards exceptions through fixed guest stubs; forced
stop/reset/revoke still rely on the guest's patched host IRQ handoff, so this
is not an EL2-style guarantee.

The closest source-tree model is the existing arch/arm64/machine layer, which
already contains hosted IRQ and time implementations. The Kconfig help
compares this separation to UML's private IRQ, time, and SMP implementations.
Use xnuDroid mode4 as a narrower reference for the guest/loader boundary and
for carrying address translation through guest page-table and physical-address
operations. Its XNU 16 KiB chunk choice is specific to that guest and is not a
Linux page-size requirement.

## Patch review rule

Every Guest patch should answer five questions before implementation:

1. Which bare-metal assumption does this Linux path make?
2. What guest-local behavior replaces it?
3. Which operation, if any, is delegated to the loader, and through which ABI
   call?
4. What happens if the loader refuses the operation or the guest faults?
5. Which boot checkpoint or test proves this patch works?

Keep generic Linux behavior intact wherever it is guest-private. Put
host-specific code under CONFIG_HOSTED, prefer one hook at a real platform
boundary, and avoid scattered changes to generic scheduler or MM code unless
the architecture contract requires them.

## Guest patch layers

### 1. Configuration and platform boundary

arch/arm64/Kconfig.hosted defines the supported profile. Make it the
authoritative capability list for the initial guest: ARM64, 4 KiB pages,
39-bit VA, one CPU, no real irqchip, no host timer programming, and no
unapproved MMIO, DMA, or device driver probing. The guest DT should describe
only CPU, memory, and explicitly virtualized devices.

The build checker should reject configurations that re-enable unsupported
facilities. Keep this separate from runtime patches so an apparently
successful build cannot silently include a driver that probes host hardware.

0040 makes MPAM host-owned.  The guest sees the MPAM capability as absent,
and the readiness checks that would read `MPAMIDR_EL1` or write
`MPAM1_EL1`/`MPAM0_EL1`/`MPAMSM_EL1` are compiled out under CONFIG_HOSTED.
`scripts/check-hosted-hardware.py` rejects any remaining MPAM register access
in the linked image.

### 2. Entry, early boot, and private address space

__hosted_entry is the guest machine boot contract. Specify the entry
registers, exception level, initial TTBR/VBAR state, kernel VA, DTB address,
shared call-gate mapping, and which registers are owned by the host. Early
boot establishes the guest own kernel mappings without performing native
firmware, PSCI, or MMU bring-up. Each transition to a new guest TTBR must be
validated and acknowledged by the loader. A missing acknowledgement ends the
guest boot.

Keep this logic in the arm64 entry and early page-table code. Emit named stage
markers for entry, initial mapping, final root, exception setup, time setup,
and rest_init so every failure has a last known checkpoint.

Existing pieces are 0001-hosted-entry.patch,
0002-hosted-safe-pagetables.patch, and the TTBR part of
0004-hosted-abi.patch.

### 3. One hostcall gate and capability contract

arch/arm64/kernel/hosted.c remains the only Guest upcall implementation.
All call sites use typed wrappers from asm/hosted.h. Freeze the ABI version,
capability negotiation, argument widths, return conventions, sleepability,
and terminal-call behavior. Calls unsupported by the loader fail explicitly.
The guest must not fall back to direct hardware access after a refusal.

Separate the ABI existence from its availability. A declared console,
memory, timer, or SMP call must not be presented as supported until the
loader implements it and the paired build advertises that capability.

Existing foundation is 0004-hosted-abi.patch, extended by
0009-hosted-guest-death.patch and 0010-hosted-runtime.patch.

### 4. Exception state and logical interrupts

Keep Linux guest-local exception handling where the exception is valid for
the guest. The loader owns physical VBAR and installs a forwarding vector;
the guest's original vector entries are entered through fixed stubs that
preserve x16/x17 and flags. The loader must restore host vectors and host
state before it runs host C code. Fatal guest exceptions must terminate
through the call gate with ESR/FAR/ELR or an unambiguous failure reason.

The guest logical IRQ mask is separate from the CPU physical DAIF mask.
Linux local_irq_* and saved pt_regs semantics must continue to work for
locks and interrupt bookkeeping without allowing the guest to retain a
physical IRQ mask. The loader owns physical I and clears it on every return
after TRACE 1, including after HOST_IRQ; guest exception returns force I=0
and A/F=1.
Synthetic timer events are delivered only at defined poll/idle return
points. They use the normal Linux IRQ/tick path with a guest-mode register
frame.

This is the highest-risk patch layer. Review every raw DAIF access, exception
entry and return, idle instruction, IRQ-stack assumption, softirq path, and
IRQ-work/IPI dependency. Keep a path matrix showing the native and hosted
behavior for each.

Existing pieces are 0007-hosted-irq-ownership.patch,
0011-hosted-irq-state.patch, 0012-hosted-irq-paths.patch,
0014-hosted-irq-work.patch, 0016-hosted-irq-stack-init.patch, and
0029-hosted-physical-irq-ownership.patch; 0035 removes the remaining guest
physical DAIF writes from context-switch and IRQ-stack paths and masks
SError/FIQ on guest returns. 0039 clears the host-owned A/F bits from the
saved guest pstate at entry so user signal frames remain valid.

### 5. Time, tick, and cooperative scheduling

Retain Linux timekeeping and scheduling. The hosted machine layer supplies a
read-only clocksource and a single software one-shot clockevent. The loader
owns the physical timer and sleeps only when the guest reaches a safe
hostcall. On return, an expired timer is delivered through Linux ordinary
tick path.

The guest scheduler remains Linux scheduler, but this is cooperative with
respect to the host. A guest loop that never calls the loader cannot be
forcibly stopped by the current architecture. Put yield/poll points at
well-defined idle and boot boundaries. Document which loops are allowed to
run without a hostcall and how stop latency is bounded in supported paths.

Existing pieces are 0003-hosted-yield.patch,
0006-hosted-time.patch, 0008-hosted-time-guard.patch,
0010-hosted-runtime.patch, and 0015-hosted-init-poll.patch. 0035 removes the
remaining kernel/vDSO CNTFRQ/CNTVCT reads, CNTKCTL writes, hardware delay
loops, and FPMR/OS-lock accesses; guest time is software-based. The current
hosted_yield wrapper has no real call site, so it should not be counted as a
working scheduling feature yet.

### 6. Diagnostics, orderly exit, and failure

The guest needs diagnostics before console_init() as well as after it. Add
an early console path backed by a loader-supported console or a bounded shared
log buffer. Connect it to earlycon/printk deliberately. Keep trace markers and
the loader ledger as the durable record when the guest cannot print.

Define three terminal outcomes. EXIT is normal completion, RESET is a
guest reboot or poweroff request that leaves the phone running, and FAIL is
a fatal guest condition whose state must be reaped. They must never return to
ordinary guest execution. Test panic before console initialization, panic
after initialization, synchronous fatal exception, orderly reboot, and an
unexpectedly returning terminal hostcall.

Existing pieces are 0009-hosted-guest-death.patch and
0010-hosted-runtime.patch. The console wrapper exists but is not wired to
printk, and the current ABI matrix marks it unsupported. This is an important
gap for making boot failures diagnosable.

### 7. Guest boot target and device model

Define the first complete guest success target as reaching rest_init,
starting a deliberately minimal in-guest init workload, reporting its result,
and exiting cleanly. Decide how that workload is supplied before enabling
filesystem or device drivers. Initially avoid real UART, GIC, architected timer
programming, PSCI, PCI, DMA, and arbitrary MMIO. Add a virtual device only
when its device-tree contract and loader backend are both implemented.

The existing milestones cover start_kernel, early architecture setup,
IRQ/time initialization, initcall levels, and rest_init. Extend them to
distinguish a healthy init path from merely reaching the end of kernel
initialization.

## Ordered implementation plan

1. Freeze boot and ABI contracts. Document entry registers, supported
   capabilities, terminal semantics, exception ownership, and boot markers.
   Keep the current 4 KiB and single-vCPU target.
2. Make a tiny Guest probe reliable. Enter through __hosted_entry, make one
   HELLO, install and acknowledge the final TTBR, report a trace, and exit.
   Verify host state restoration on every path.
3. Close exception and lifecycle paths. Cover synchronous faults, panic,
   stop, reset, exit, and unload cleanup before expanding boot work.
4. Add early diagnostics. Wire a supported console/log transport to the
   Guest early boot, then prove failures before and after console_init() are
   distinguishable.
5. Complete time and cooperative event delivery. Validate clocksource,
   one-shot timer, logical IRQ state, idle, and stop polling through the normal
   Linux tick path.
6. Reach a controlled init workload. Boot through rest_init, run a minimal
   init test, capture its result, and exit without enabling arbitrary host
   devices.
7. Expand memory and devices under separate contracts. Integrate sparse
   memory as a focused Guest MM change. Add virtual devices only as matched
   Guest and loader features. Consider SMP after the single-vCPU lifecycle is
   stable.

## How to use the reference projects

Use the current KO runtime (`loader/ko-hosted`) as the behavior reference for
the single-vCPU switch, hostcall semantics, and Linux boot checkpoints.

Use xnuDroid mode4 to study the complete boundary between a hosted kernel and
its loader, especially the places where guest physical addresses and host
physical addresses are translated. Use Linux arm64 platform and hosted
machine-layer conventions to place the guest changes. The mode4 page size and
its XNU VM internals are properties of that XNU design.
