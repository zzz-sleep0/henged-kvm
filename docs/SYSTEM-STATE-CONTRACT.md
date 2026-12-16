# Hosted Guest System-State Contract

This contract covers the single-worker implementation. Validation of an older guest does not cover the 0031 return gate.

## Execution model

The guest is a trusted EL1 peer running on one pinned host kthread. The KO
switch stub installs early guest roots and restores the host context. The
loader owns physical VBAR for the whole guest entry: its forwarding vector
saves x16/x17 on the active guest stack and branches to fixed guest stubs,
which restore the pair and enter the original guest vector entries. The
guest build skips its own VBAR writes under CONFIG_HOSTED, and the loader
rejects a saved guest VBAR that differs from the installed one. At TRACE 1
the guest arms physical host IRQ handoff; its IRQ entry then hands physical
host IRQs to the loader, which services them and resumes the guest. The
single worker stays on CPU0 across host calls.

The guest profile keeps KPTI, SDEI, Spectre-BHB hardening, suspend,
hibernation and CPU PM disabled; `check-hosted-config.py` requires those
settings so no compiled path replaces the loader-owned VBAR.  After TRACE 1, a normal call returns with physical IRQs enabled.
The loader keeps IRQs masked through its physical IRQ stub until ERET.
The EL0 and EL1 synchronous return paths use a separate BLR to the loader
at shared offset 0x2100. It forces I=0 and A/F=1 in the return PSTATE,
masks IRQs and writes ELR and SPSR together. The guest finishes the fixed
register restore and ERET sequence checked in the linked Image. This closes
the nested IRQ window between writing ELR and returning. Both sides must
use the same ABI. A corrupt stack or mapping can still defeat handoff.

The guest owns private page tables, guest memory, guest scheduler state, guest TLS and guest exception state. The host owns its current task, host page tables, host exception vectors, host per-CPU state, real IRQ/timer state and loader lifecycle.

Each full boot, including reset, receives a fresh 32-byte /chosen/rng-seed
in its private DTB. The loader rejects an uninitialized host RNG. Only the
zero placeholder belongs in the hashed template. Linux consumes the seed
during its normal early FDT scan. The hosted cycle counter separately
provides timing samples and is never used as a substitute for this seed.

The loader also owns a virtual-hardware presence ledger for memory, time,
timer, console and irq. A populated guest starts with every facility present.
The guest reads the ledger through HOSTED_CALL_VHW and uses facilities through
hostcalls. A `deny` marks a facility absent without forcing an exit; matching
hostcalls and the VHW query return EPERM while the guest keeps running. A
`revoke` marks the same presence bit and forces the next hostcall or host IRQ
handoff to exit. A reset restores the presence ledger, forces the same exit,
rebuilds guest RAM from the staged image, and re-enters within the same
operation.

## State classes

| State | Owner while guest runs | Required handling |
|---|---|---|
| `TTBR1_EL1` | guest | save host, install validated guest root, restore host on every exit |
| `VBAR_EL1` | loader | install the loader forwarding vector; guest vector entries run behind fixed stubs; verify the saved guest VBAR at hostcalls |
| `TPIDR_EL1` | guest | save host and restore guest/host around every hostcall |
| `TPIDR_EL0` / `TPIDRRO_EL0` | guest | save and restore around every hostcall |
| `SP_EL0` | guest | save host, clear or install guest value deliberately, restore host |
| `SP` | current execution context | host stack for host C; guest stack only for guest; probe callbacks must not overwrite guest SP |
| `DAIF` | host | guest logical IRQ mask is software state; physical I is loader-owned and cleared on every guest return after TRACE 1, including HOST_IRQ; guest exception returns force I=0 and A/F=1; saved guest pstate hides A/F |
| TCR_EL1 | shared architecture | check 39-bit VA and 4 KiB granules on entry, preserve on switches |
| MAIR_EL1 | shared architecture | require normal write-back memory at index 0, preserve on switches |
| SCTLR_EL1 | shared architecture | require MMU and caches, little endian, WXN clear, preserve on switches |
| CPACR_EL1 and MDSCR_EL1 | shared architecture | clear at initial guest entry, save and restore per context |
| TTBR0_EL1 | shared architecture | private empty root at guest entry, refresh worker roots after host calls |
| ESR_EL1, FAR_EL1, ELR_EL1, SPSR_EL1 | shared architecture | preserve exception state across host calls |
| CSSELR, CONTEXTIDR, PAR, AFSR0/1, AMAIR, CNTKCTL | shared architecture | separate EL1 snapshots, initialized to zero on guest entry. Guest EL0 counter reads trap into the guest TIME wrapper |
| CNTFRQ_EL0, CNTVCT_EL0 | host | guest kernel uses HOSTED_CALL_TIME; direct reads/writes are compiled out; vDSO hardware-counter path is disabled and falls back to syscalls; CNTFRQ trap emulation returns the hosted frequency |
| FPMR / FP8 | host | guest feature and HWCAP disabled; FPMR reads/writes compiled out; FP/SIMD context remains Q0-Q31/FPCR/FPSR only |
| OSLAR_EL1, OSDLR_EL1 | host | guest debug-lock clear is a no-op under CONFIG_HOSTED |
| MPAM1_EL1, MPAM0_EL1, MPAMSM_EL1, MPAMIDR_EL1 | host | guest MPAM capability is forced off and the CPU-info/CPU-feature MPAM reads and enables are compiled out under CONFIG_HOSTED |
| CurrentEL | host | check for EL1 before mapping or running |
| PSTATE.PAN | shared architecture | save/restore via the PAN register; clear for initial guest entry |
| PSTATE.DIT, PSTATE.SSBS | shared architecture | save/restore via the DIT/SSBS system registers; clear for initial guest entry |
| ICC_SRE_EL1 | host | no switch access, the guest GICv3 CPUIF capability is disabled and `gic_enable_sre()` is compiled out under CONFIG_HOSTED |
| FP/SIMD (Q0-Q31, FPCR, FPSR) | shared architecture | save/restore host and guest around every switch; initialize guest hardware state from a zeroed save area |
| PAC, SVE, SME, BTI and MTE data | host | guest config disables PAC/BTI/SVE/SME/MTE; PAC keys and SVE/SME data are not exchanged |
| Kernel-mode NEON | host | guest config disables kernel-mode NEON; user FPSIMD state uses the switch-saved FP/SIMD context |

The switch state block is 680 bytes (85 words). Its runtime VA is carried in a
literal at the end of `switch_blob` and patched by the loader; the block itself
is at shared page 1 offset 0x1c00, alongside the host and guest FPSIMD save
areas. `guest_irq_enable` is loader policy for the probe vector, not
guest-visible architecture state. Page 0 contains switch code below offset
0x800 and the loader's diagnostic vectors above it. The host and guest
must keep the active mapping compatible throughout a call. Register saves
cannot recover from a guest that destroys this mapping. Local translation
invalidation is part of each switch. This design provides no EL2 isolation.

## Entry invariants

Before `switch_host_enter` branches to guest:

1. Host x19–x30, SP, DAIF, VBAR, TTBR1, TPIDR state and SP_EL0 are saved.
2. `guest_ttbr` has passed the loader range and page-table validation.
3. The shared stub has identical VA and PA mappings in both tables. The guest entry is in the guest image or the short probe page.
4. `guest_sp` points into the reserved guest block and is 16-byte aligned.
5. Probes preserve the selected guest SP. Guest SP_EL0, TLS and per-CPU base are cleared before probe A2.
6. Guest vector and fault state are initialized before guest execution.
7. Host FPSIMD is saved before guest execution; the initial guest FPSIMD state is loaded from a zeroed save area, and guest PSTATE.PAN/DIT/SSBS are cleared.
8. The guest image carries the hosted GIC CPUIF/IPI and software-state patches: no GICv3 CPUIF capability, no GICv5 probe or other direct GIC access, no direct CNTKCTL/CNTFRQ/CNTVCT/FPMR/OS-lock access, no vDSO hardware counter, and no silent remote-IPI drop. Patch 0028 keeps the host-owned PSTATE.A/F out of guest `pt_regs`, so `valid_user_regs()` accepts signal frames.
9. The guest is pinned to the selected host CPU.

## Hostcall invariants

A hostcall is synchronous and non-reentrant in the first release. The stub must:

1. capture guest call arguments and guest state;
2. switch to host TTBR1/VBAR/TLS/SP state;
3. call the host handler only in the host kthread context;
4. record exactly one ledger entry;
5. either restore the guest state or set an exit reason and return to the host caller;
6. never sleep from ctl0, panic notifier context, hard IRQ, softirq or a held spinlock.

See the [call matrix](HOSTED-ABI-MATRIX.md) for sleep and event semantics.

## Exit and lifetime

A terminal call returns through the original host stack frame. The worker
publishes the final result after unwinding, then parks. A Linux image that
was entered normally stays consumed until unload. An explicit loader reset
discards guest RAM and rebuilds it from the staged image before re-entering.
A queued request can be canceled before entry. A full Linux guest accepts a stop at the next hostcall or
host IRQ handoff, and accepts a forced reset or revoke at the same points;
the loader-owned-vector probe exits when a real host IRQ enters that
vector. The full guest's physical VBAR remains loader-owned; its original
vector entries execute behind the forwarding stubs. The `guest_spin`
parameter exercises the no-hostcall case: a TRACE return event loops in
the guest until the next host IRQ handoff delivers the stop.

On unload the KO stops admitting requests, removes its sysfs group, drains the
private workqueue with destroy_workqueue(), discards uploads and staged files,
and unregisters its device. The worker owns teardown; a guest that never
returns through a hostcall or host IRQ handoff can block cancellation and
unload. No panic notifier or asynchronous timer holds a callback into the
module. The KO owns its guest pages and staged firmware references and releases
them during teardown.

## P0 acceptance checks

The following static evidence is required for changes to the single-worker runtime:

- C and assembly state offsets agree;
- all system-register reads/writes are listed in the contract;
- probe paths cannot alter the selected guest stack;
- guest thread pinning is visible before the first wake;
- no hostcall can sleep in ctl0 or panic context;
- KO unload drains the workqueue and leaves no callbacks into the module;
- guest and loader use one ABI version and one release manifest.
- `scripts/check-hosted-hardware.py` finds no forbidden host-hardware MRS/MSR in guest text or embedded vDSO.
