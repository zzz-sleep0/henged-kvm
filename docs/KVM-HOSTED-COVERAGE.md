# KVM/arm64 to hosted EL1 coverage matrix

Status: coverage audit and implementation checklist, based on the current
`dev/hosted-runtime-v1` tree and the Android common 6.1 KVM source in
`ddk/src/android14-6.1/arch/arm64/kvm`. The active KO switch/runtime is
implemented in `loader/ko-hosted` and has booted a Linux guest through
initramfs; legacy KPM findings are retained as history only.

> Patch numbers in older sections below refer to the pre-consolidation
> series. The final series is listed in `docs/PATCH-SERIES.md`: old 0041 is
> 0029, and old 0006/0007/0008/0010/0011/0015/0033/0035/0040 are now
> consolidated into 0030.

## Reference-version policy

This loader runs against the DDK's Android 6.1 kernel, so the **DDK 6.1 KVM
source is the primary reference** for both the trap list and the software
vCPU state machine. The guest kernel is Linux 7.4-rc5; its KVM tree is used
only as a delta check for optional features actually enabled by the hosted
guest configuration. Features the 6.1 KVM would hide must not be exposed by
the guest state machine; the 7.4-only exit classes (for example GCS and ERET)
are therefore not on the current path.

Wave 1 is patch `0029-hosted-emuel2-exec.patch`: execution-flow traps that
KVM takes through HCR_EL2 (WFI/WFE/WFET/WFIT and HVC/SMC) call the loader
through `emuel2_*` entry points. Hardware-state traps remain wave 2.

## Why KVM is the reference

KVM/arm64 is the closest complete model of "a Linux guest running beside a
host kernel while the host owns the machine". KVM relies on EL2 to trap
guest operations that touch host-owned state. This project has no EL2: both
kernels run at EL1. Every operation KVM intercepts must therefore become one
of:

1. **guest patch + explicit loader call**: the guest no longer executes the
   privileged or host-global operation directly; it calls a typed wrapper
   that enters the loader through the shared stub;
2. **guest-private implementation**: ordinary Linux state remains native in
   the guest and needs no loader involvement;
3. **loader-side boundary check**: ownership, validation, state save/restore
   and lifecycle rules enforced at entry, exit, TTBR installation and
   hostcall boundaries.

There is no fourth category in which the loader "traps" an unexpected guest
access. A guest that directly writes a host-owned system register or device
is not stopped by hardware at EL1. For this reason the forbidden-access list
below must be enforced by configuration, device tree, code review, and
disassembly/static checks of the built Image.

## Classification rules

- **REDIRECT**: KVM would trap or emulate it from EL2. The guest must be
  patched so the operation is never executed raw. Unsupported requests must
  fail closed through the ABI.
- **PRIVATE**: normal guest kernel behaviour with no host-global effect. Keep
  it native; do not add loader calls.
- **VALIDATE**: the host owns the resource or lifetime. The loader must check
  or control it at a defined boundary; it does not continuously intercept it.

Each row has an owner, a current status, and a required proof. A row is not
complete until the proof exists.

## KVM trap inventory and hosted mapping

| # | Area | KVM reference | Class | Hosted replacement | Current state in tree | Required proof / gap |
|---:|---|---|---|---|---|---|
| 1 | `WFI` / `WFE` / timed wait | `handle_exit.c:93` `kvm_handle_wfx`; `ESR_ELx_EC_WFx` | REDIRECT | `emuel2_wfe()`/`emuel2_wfi()` BLR call points replace the central barrier/cmpwait and fatal/idmap WFx sites; loader implements the DDK 6.1 `kvm_handle_wfx` split | Patch 0029; idmap/early loops compiled out under CONFIG_HOSTED; loader WFE yield/WFI wait; IDLE/YIELD remain for the hosted timer path | Strict executable-section audit rejects any raw WFx; test stop and timer wake at idle |
| 2 | `HVC` / `SMC` and PSCI | `handle_exit.c:29` `handle_hvc`, `handle_smc`; `hypercalls.c`, `psci.c` | REDIRECT | `emuel2_smccc_call()` with `hosted_emuel2_smccc_frame`; C wrappers preserve the SMCCC API; no raw HVC/SMC in guest text; direct EL2 setup/probe HVCs compiled out | Patch 0029; `smccc-call.S` excluded under CONFIG_HOSTED; loader returns the unsupported-service result for the no-firmware profile; terminal reset/exit/panic still use the hosted terminal calls | Strict audit across all executable sections; test orderly reboot, poweroff and panic paths once the profile exposes them |
| 3 | Architected timer registers (`CNTP_*`, `CNTV_*`, `CNTKCTL`, timer frequency) | `sys_regs.c:1720` `access_arch_timer`; `arch_timer.c` | REDIRECT | `TIME`, `TIMER`, `IDLE` hostcalls; software one-shot clockevent; host owns the real timer | Patches 0006, 0008, 0010 replace `time_init` and provide hosted time; 0035 removes guest CNTKCTL/CNTFRQ/CNTVCT and vDSO hardware-counter access; TIME/TIMER in ABI | `check-hosted-hardware.py` rejects direct timer registers; test counter, deadline, expiry and late tick |
| 4 | Physical IRQ / FIQ / GIC / vGIC sysregs | `handle_exit.c:225+`; `vgic-sys-reg-v3.c`; `sys_regs.c` `ICC_*` descriptors | REDIRECT + VALIDATE | Guest keeps a private logical IRQ mask; loader owns GIC and real DAIF; timer events delivered through the normal tick path | Patches 0005, 0007, 0011, 0012, 0014, 0016, 0024, 0029, 0033, 0035, 0039; `hosted_irqchip()` avoids native GIC init; ARM64_HAS_GICV3_CPUIF is disabled and ICC_SRE_EL1 stays host-owned; guest pstate hides A/F and the IRQ entry is a handoff trampoline; ABI IRQ_SET | No GIC driver/config; `gic_enable_sre()` compiled out under CONFIG_HOSTED; verify tick delivery and host IRQ handoff without a guest GIC access |
| 5 | Memory aborts: instruction/data fault, stage-2 permission and translation faults, MMIO emulation | `handle_exit.c:214` `kvm_handle_guest_abort`; `mmu.c:1680`; `mmio.c` | REDIRECT for host/device windows; PRIVATE for guest RAM | No stage-2 and no MMIO trap. Guest RAM is private and backed by owned host pages; host/device MMIO must not be described in DT or mapped. Fatal faults terminate through `FAIL` | Patches 0001/0002/0013 implement early guest mappings and contiguous boot memory; ABI has `FAIL`; sparse GPA/HPA conversion is not implemented | DT/config audit against device MMIO; page-table walk before guest TTBR install; fatal fault tests; sparse GPA/HPA contract |
| 6 | Generic VM system registers (`SCTLR_EL1`, `TTBR0/1_EL1`, `TCR_EL1`, `MAIR_EL1`, `VBAR_EL1`, `TPIDR*`, `CONTEXTIDR_EL1`, `CPACR_EL1`, `MDSCR_EL1`) | `sys_regs.c:1385` table; `access_vm_reg`; `debug.c` | VALIDATE (shared arch state) | Switch stub saves/restores host and guest state; loader owns physical VBAR and forwards exceptions through fixed guest stubs; guest owns its private tables. Loader validates TTBR root and shared stub mapping | KO switch/contract implemented; `VBAR` ownership checked at every guest hostcall | Machine-checked C/asm offsets; audit every system-register read/write; repeated entry/exit restores host state |
| 7 | ID and discovery registers (`ID_AA64*`, `CCSIDR`, `CLIDR`, `CSSELR`, cache/PMU ID, `MIDR`, `MPIDR`) | `sys_regs.c` `access_id_reg`, `access_ccsidr`, `access_clidr`, `reset_mpidr` | VALIDATE / REDIRECT if feature-visible | Hosted profile must not let the guest enable features that are absent from the contract. Preserve only the fixed 4 KiB / 39-bit / single-vCPU profile; larger policy is still open | `KVM` and many feature configs are disabled, but guest reads host registers directly and has no sanitising layer | Decide which ID reads are allowed as read-only host facts; audit feature-dependent code paths; add sanitised values if needed |
| 8 | Debug registers, breakpoints, watchpoints, single-step, `BRK` | `handle_exit.c:145` `kvm_handle_guest_debug`; `debug.c`; `sys_regs.c` debug descriptors | PRIVATE for guest bugs; REDIRECT for fatal/uncontrolled | Guest owns normal kernel debug exceptions; `BUG`/panic must terminate through `FAIL`. No host debug resource may be programmed | Patch 0009 handles panic/fault reason; debug config is mostly off, but `CONFIG_CORESIGHT=y` and PMU/debug surface is not fully disabled | Audit debug register accesses; ensure guest BUG/panic always reaches `FAIL` before console dependence |
| 9 | Performance monitors and self-hosted trace | `debug.c` `MDCR_EL2` trap policy; `pmu.c`, `pmu-emul.c`; `sys_regs.c` PMU/trace descriptors | REDIRECT / disable | Not available to the guest. Guest must not program host PMU, SPE or CoreSight; unsupported accesses must be impossible or fail | Current guest `.config` still has `CONFIG_PERF_EVENTS=y`, `CONFIG_ARM_PMU=y`, `CONFIG_ARM_PMUV3=y`, `CONFIG_ARM_SPE_PMU=y`, `CONFIG_CORESIGHT=y`; `check-hosted-config.py` does not reject them | Extend config checker and guest configuration; audit Image for `PM*`/`TRC*`/`MDCR` accesses |
| 10 | FP/SIMD, SVE, SME, PAC, BTI, shadow call stack | `handle_exit.c:221` `handle_no_fpsimd`; `fpsimd.c`; `handle_sve`; `kvm_handle_ptrauth` | PRIVATE only if guest owns state; otherwise disabled | Host and guest FPSIMD Q0-Q31/FPCR/FPSR are saved/restored by the loader; guest initial FPU state is zeroed; guest SVE/SME/PAC/BTI/SCS and kernel-mode NEON are disabled | Switch contract and implementation now carry host/guest FPSIMD; PAN, DIT, and SSBS are also switch state; `arch/arm64/configs/guest_defconfig` disables SVE/SME/PAC/BTI/MTE with `CONFIG_HOSTED=y` | Audit no guest FPSIMD escape on host IRQ/hostcall; keep guest SVE/SME/PAC/BTI/SCS and kernel-mode NEON disabled |
| 11 | `SError` / RAS | `handle_exit.c:30` `kvm_handle_guest_serror`; `handle_exit_early` | REDIRECT to terminal failure | Host-owned asynchronous error must not be ignored or turned into an endless guest loop; guest fatal path must report `FAIL` and unwind | ABI has `FAIL`; no dedicated SError/RAS test or policy is documented | Define SError ownership in system-state contract; force a test path and confirm loader survives guest error |
| 12 | Console | KVM uses host UART/console outside EL2 trap path | REDIRECT through ABI if available | `CONSOLE` hostcall with bounded shared buffer; loader copies synchronously and refuses safely; pre-console failures use ledger/progress | Patch 0018 wires `hosted_console_init`; ABI defines CONSOLE; KO implements it through guest page-table walking with bounded copies | Verify pre/post-`console_init` failures are distinguishable; base probe exercises CONSOLE |
| 13 | Guest RAM allocation and ownership | KVM allocates host pages for guest memory outside the guest | VALIDATE (loader owns lifetime) | Loader allocates and retains host pages for the whole guest lifetime; `populate` fills them; guest never calls host allocator directly (`MEMORY` is fail-closed) | `ram.h`, `populate.h`, `hosted-memory.h`; KO control/upload path and 4 KiB tests pass offline/device preflight | Verify page ownership across run/cancel/unload; sparse vs contiguous contract; no release while guest active |
| 14 | SMP / CPU hotplug | KVM handles `PSCI CPU_ON/OFF` and `SMP_CPU` | REDIRECT (unsupported) | Single vCPU only; `SMP_CPU` returns `EPERM`/`NOSYS`; guest must not bring up CPUs | ABI `SMP_CPU`; arm64 `SMP=y` is architectural, `NR_CPUS=2`, DT has one CPU, and the guest has no IPI controller; patch 0034 panics on any guest IPI send | Confirm kernel runs single-CPU without CPU bring-up; verify no guest IPI send occurs during full userspace/systemd boot; keep fail-closed |
| 15 | Memory mapping width and early boot | KVM stage-2 maps arbitrary guest pages and handles faults lazily | PRIVATE + VALIDATE | Guest builds its own tables; loader validates root and mapping range. Current boot requires a single contiguous mappable image/RAM region; sparse support is planned later | Patches 0001–0002/0013/0017; `KO-RUNTIME-ARCHITECTURE.md` documents the gap | Prove image/RAM mapping address math and checkpoint `0x46`; then implement audited GPA/HPA conversion |

## KVM trap causes that need an explicit "not applicable" decision

These appear in `handle_exit.c` but must not be silently forgotten:

- AArch32 `CP15`/`CP14`/`CP10` instructions: the hosted guest is arm64-only;
  reject AArch32 compat if any path could execute it (`CONFIG_COMPAT` policy).
- `ESR_ELx_EC_FP_ASIMD`, `ESR_ELx_EC_SVE`, `ESR_ELx_EC_PAC`: covered by the
  feature profile in row 10; confirm the guest cannot execute them raw.
- Illegal exception return / unknown EC: guest fatal path must reach `FAIL`;
  do not rely on the host kernel to recover from malformed guest state.
- `KVM_EXIT_MMIO` and userspace MMIO completion: not supported in the hosted
  design; do not add a virtual device until both guest and loader contracts
  exist.

## Baseline patch coverage against this matrix

| Patch | Primary matrix rows | Notes |
|---|---|---|
| 0001-hosted-entry | 6, 15 | Guest entry and initial mapping contract |
| 0002-hosted-safe-pagetables | 6, 15 | Safe page-table construction and TTBR handoff |
| 0003-hosted-yield | 1, 4, 13 | Yield/idle points and trace checkpoints |
| 0004-hosted-abi | 1–5, 8, 11–14 | Single hostcall gate and ABI header |
| 0005-hosted-machine-layer | 4, 14 | Hosted machine layer, IRQ bring-up |
| 0006-hosted-time | 3, 4 | Hosted time init |
| 0007-hosted-irq-ownership | 4 | Logical vs physical IRQ ownership |
| 0008-hosted-time-guard | 3 | Timer frequency/range guard |
| 0009-hosted-guest-death | 2, 8, 11 | Reboot/poweroff/panic/fault terminal paths |
| 0010-hosted-runtime | 1, 3, 12 | Runtime time/idle/timer wrappers |
| 0011-hosted-irq-state | 4 | Logical IRQ state preservation |
| 0012-hosted-irq-paths | 1, 4, 8 | Entry/exit and IRQ path adjustments |
| 0013-hosted-boot-memory | 5, 15 | Guest boot memory registration |
| 0014-hosted-irq-work | 4, 14 | IRQ work without host SMP assumptions |
| 0015-hosted-init-poll | 1, 4 | Poll points between initcalls |
| 0016-hosted-irq-stack-init | 4 | IRQ stack setup under hosted mode |
| 0017-hosted-early-page-budget | 15 | Early page-table budget/layout |
| 0018-hosted-boot-console | 12 | Early boot console transport |
| 0019-hosted-entry-probe | 1, 2, 6 | Bounded probe before full image entry |

## Immediate audit gaps (highest priority first)

1. **Forbidden-access enforcement is missing.** `scripts/check-hosted-config.py`
   checks the core profile but does not reject `CONFIG_ARM_PMU`,
   `CONFIG_ARM_PMUV3`, `CONFIG_ARM_SPE_PMU`, `CONFIG_CORESIGHT`,
   `CONFIG_PERF_EVENTS`, `CONFIG_ARM_GIC*`, `CONFIG_ARM_ARCH_TIMER`,
   `CONFIG_KERNEL_MODE_NEON`, `CONFIG_XEN`, `CONFIG_VIRTIO`, `CONFIG_SMP`,
   and similar host-facing facilities in the guest config. Either disable them
   or document why each is unreachable and add an Image audit.
2. **Static Image auditing is partially implemented.**
   `scripts/check-hosted-hardware.py` gates host-owned timer/GIC/FPMR/OS-lock
   system-register instructions in guest text and the embedded vDSO;
   `scripts/audit-hosted-image.py` reports WFx/HVC/SMC.  Remaining: debug,
   trace, PMU and device-MMIO audit plus an explicit allowed-exception list.
3. **KO switch integration is implemented.** The active EL1 entry/switch is
   `loader/ko-hosted/switch.S` and `runtime.c`; the legacy KPM
   `gtest.c`/`switch.S` is retired history. Continue auditing KO state
   save/restore and unload/lifecycle behavior.
4. **Loader service coverage is active.** The current KO implements the
   console, time, timer, idle, memory, IRQ_SET, TTBR and exit paths used by
   the Linux boot. Audit remaining services and failure paths against the
   current runtime; the legacy KPM dispatcher's `ENOSYS` behavior is
   historical.
5. **No test for terminal/fault paths.** Reboot, poweroff, panic, fatal fault
   and SError need explicit tests that prove the loader reaps the guest and
   the phone stays alive.
6. **Sparse memory contract remains open.** Contiguous boot can proceed first,
   but the GPA/HPA conversion audit must be designed before enabling scattered
   4 KiB pages.

## Pre-implementation audit findings

Read-only audit of the current artifacts (no project source changes):

### Guest configuration still exposes host-facing facilities

The current guest `.config` (from the 4 KiB build under
`artifacts/guest-arm64-4k-49217508305/`) still enables:

- `CONFIG_PERF_EVENTS=y`, `CONFIG_ARM_PMU=y`, `CONFIG_ARM_PMUV3=y`,
  `CONFIG_ARM_SPE_PMU=y`, `CONFIG_CORESIGHT=y` (and several CoreSight
  sub-drivers);
- `CONFIG_ARM_GIC=y`, `CONFIG_ARM_GIC_V3=y`, `CONFIG_ARM_GIC_V3_ITS=y`;
- `CONFIG_ARM_ARCH_TIMER=y`, `CONFIG_COMMON_CLK=y`;
- `CONFIG_XEN=y`, `CONFIG_VIRTIO=y` and several virtio front-ends;
- `CONFIG_SMP=y`, `CONFIG_NR_CPUS=512`, `CONFIG_COMPAT=y`;
- `CONFIG_KERNEL_MODE_NEON=y`, `CONFIG_BPF_JIT=y`;
- `CONFIG_ARM_PSCI_FW=y`, `CONFIG_CPU_MITIGATIONS=y` and most arm64 errata
  workarounds.

Many of these will not probe on a DT containing only CPU and memory, but the
code is linked into the Image and some initcalls/cpufeature callbacks always
run. `scripts/check-hosted-config.py` only checks the small core profile and
does not reject any of the above.

### Raw WFI/WFE/HVC/SMC remain in the Image

A disassembly scan of the current guest `vmlinux` found 165 occurrences in
102 functions. Notable groups:

- **HVC/SMC in firmware/psci/smccc paths:** `arm_smccc_version_init`,
  `__arm_smccc_hvc`, `__arm_smccc_smc`, `__invoke_psci_fn_*`,
  `spectre_v2_enable_mitigation`, `spectre_v4_enable_mitigation`,
  `has_spectre_v2`, `has_spectre_v4`, `has_spectre_bhb_fw_mitigation`,
  `call_*_arch_workaround_1`, `smccc_trng_*`, `random_init_early`,
  `arm_smccc_hypervisor_has_uuid`, `__sdei_asm_handler`, Xen `HYPERVISOR_*`,
  and `cpufeature` GICv3 HVC probe (`HVC_GET_ICH_VTR_EL2`).
- **WFE in spinlocks and cross-CPU paths:** `queued_spin_lock_slowpath`,
  `resilient_queued_spin_lock_slowpath`, `osq_lock`, `try_to_wake_up`,
  `__smp_call_function_single`, `smp_call_function_many_cond`.
- **WFI in panic/error/secondary paths:** `panic_bad_stack`,
  `arm64_serror_panic`, `cpu_die_early`, `verify_local_cpu_caps`,
  `__secondary_too_slow`.

The guest DT has no PSCI node, so `psci_dt_init()` should not install a PSCI
conduit, and Cortex-A520 is listed as Spectre-BHB safe while Cortex-A720 is
handled by the loop mitigation rather than the firmware callback. That is a
runtime argument, not yet a proof: the guest still executes arm64 cpufeature
and errata callbacks, and any remaining HVC/SMC from EL1 can escape the
hosted boundary. WFE in spinlocks remains risky before TRACE 1 arms physical
host IRQs, or on any path that masks the physical IRQ policy.

### Legacy KPM findings (reference only, not the KO path)

- The device reports `CONFIG_CFI_CLANG=y`, `CONFIG_SHADOW_CALL_STACK=y`,
  `CONFIG_ARM64_PTR_AUTH=y`, and CFI is not permissive.
- Device KernelPatch is `0xd09` (0.13.9). The local 0.14.0 dependency has
  explicit kCFI bypass logic in `secpass.c`, while the captured 0.13.9
  reference has no such code. Its `module.c` also keeps `mod->exit()` inside
  `rcu_read_lock()`, which conflicts with the legacy KPM `gtest_exit()` calls
  to `synchronize_rcu()`/`kthread_stop()`.
- These are **legacy KPM** concerns. The development target is the standard
  GKI module `loader/ko-hosted/`. The KO is compiled with the host module
  flags (the current `main.o` command line includes `-fsanitize=kcfi` and
  `-mbranch-protection=pac-ret`) and must use ordinary CFI-compatible
  function types and standard module teardown; it does not depend on
  KernelPatch's module implementation or CFI bypass.

### Current KO runtime slice

- `loader/ko-hosted/kallrecon/` vendors Dere3046/KallRecon commit `60df897`
  (GPL-2.0-only), excluding its standalone probe and kprobe self-test.
  `hosted_init()` runs `find_kallsyms_base()` in process context; status
  exposes `sym_ready/sym_layout/sym_count/sym_fail`.
- `loader/ko-hosted/symbols.c` resolves non-STG runtime helpers
  (`set_memory_x`, `dcache_clean_pou`, `icache_inval_pou`,
  `migrate_disable`, `migrate_enable`) and calls them through narrow
  `__nocfi` wrappers so dynamic pointers do not trip KCFI.
- `loader/ko-hosted/runtime.c` plus `switch.S`/`vectors.S` implement the
  first probe vertical slice:
  - `dry` builds a private TTBR1 tree for the shared stub and verifies leaf
    PTEs without entering the guest;
  - `run` enters a generated HELLO/EXIT probe using an `__nocfi` wrapper
    around `switch_host_enter`, then restores host state;
  - `linux dry` / `linux run` map the real Image page containing
    `__hosted_entry` from the populated scattered `hosted_map`, pass
    `x5 = 0x4b4f` for the bounded 0019 probe, and enter the actual guest
    Image page.
- `loader/ko-hosted/ledger.c` records every hostcall/refusal and status
  exposes `calls`/`refused`; `runtime.c` now services TRACE/STAGE,
  TIME(counter/frequency), TIMER, IDLE, YIELD, IRQ_SET (virtual gate),
  EXIT/FAULT/RESET/FAIL and fail-closed ENOSYS/EPERM for unsupported calls.
- `scripts/audit-hosted-image.py` and `scripts/audit-hosted-config.py`
  report the raw WFI/WFE/HVC/SMC image surface and host-facing config flags
  for the KVM coverage gates.
- `HOSTED_CALL_CONSOLE` is now implemented through guest page-table walking
  and `pfn_to_online_page` (resolved via KallRecon), with bounded 256-byte
  copies to the host log. Base probe exercises HELLO/TRACE/TIME/TIMER/IDLE/
  YIELD/CONSOLE/EXIT: 11 calls, 0 refusals on device.
- Verified on device: KallRecon `layout=1 symbols=103316 seqs=yes`; base
  `dry`/`run` with sleeping TIMER/IDLE and YIELD, `linux dry`/`linux run`
  against the 49217508305 artifacts, repeated `run`, and module unload all
  succeed.

The loader-owned vector now catches a real host timer IRQ while a generated
spin probe is running (`irq run`) and returns control without a guest
hostcall.  The full Linux guest now arms physical host IRQ handoff at
TRACE 1; its IRQ entry passes host IRQs to the loader, the loader services
the pending host interrupt and resumes the guest, and `stop` is checked at
each handoff. Physical VBAR is loader-owned for the full guest: its
forwarding vector saves x16/x17 on the guest stack, branches to 16 fixed
guest stubs, and each stub restores the pair and enters the original guest
vector entry. The guest build skips its own VBAR writes under
CONFIG_HOSTED; the loader rejects a saved guest VBAR that differs from the
installed one.

The guest profile disables KPTI, SDEI, Spectre-BHB hardening, suspend,
hibernation and CPU PM, and `check-hosted-config.py` requires those
settings; otherwise guest code could replace VBAR behind the loader.

The 4K mode4 map area, full image/FDT mapping and `SET_TTBR` validation are
implemented.  A real guest run reached `sched_init`, then, after forcing
vmemmap to base pages, reached TRACE 15 (`rest_init`) and initcall stages
`0x100` through `0x107` with 1231 calls and no refusals.  A vmemmap PMD block
had mapped 2 MiB of guest physical addresses to one host block even though
the mode4 host pages are sparse; that corruption explained the crash in
`sched_init` and was fixed by the base-page vmemmap path.  Full checkpoint
evidence is in the KO logs; checkpoints use the `checkpoint` module
parameter and exit cooperatively.

With host IRQ handoff active, a full boot again reached stage `0x107`
(`calls=819`, `refused=0`); the loader logged its first serviced physical
host IRQ. A `stop` request during that boot exited at the next guest
hostcall (`call=18`). A separate `guest_spin=1` run returned
`HOSTED_EVENT_SPIN` from TRACE 1 and made no further hostcalls; the loader
logged `forced stop at call=27` at the host IRQ handoff (`rc=-125`). A
later full-boot regression on the spin-event guest reached `0x107` with
`calls=994`, `refused=0`.

With loader-owned VBAR forwarding, a full boot reached `0x107` with
`calls=819`, `refused=0`; the trace-one log recorded `guest VBAR remains
loader-owned`. The `guest_spin` stop again fired at `call=27`, and the
`linux run` and `irq run` regressions passed. The forwarding table is
searched by the guest symbol `hosted_vec_stubs`; the loader validates its
image range and fixed 16-byte stride.

The loader now keeps a virtual-hardware presence ledger
(`memory/time/timer/console/irq`) and reports `vhw_revoked` and
`vhw_resets`. With the spin guest, `revoke console` produced
`forced revoke at call=27`, `rc=-1`, `detail=revoked` and
`vhw_revoked=0x8`; `reset` produced `forced reset at call=27`,
followed by rebuilt guest RAM and a second `guest spin requested` while the
`linux boot` operation stayed running; a subsequent stop ended at
`call=27`. `populate` starts a new guest with all facilities present.
`revoke` remains terminal, while `reset` now restarts the staged guest in
place within the running operation.

The loader now exposes the virtual-hardware presence bits to the guest via
`HOSTED_CALL_VHW` and denies access for a `deny`-marked device. A
`guest_vhw=1` full-guest run denied TIME (`guest trace=512`, raw TIME access
returned EPERM, `vhw_revoked=0x2`) and console (`guest trace=259`, VHW query
returned EPERM, `vhw_revoked=0x8`); both ended `guest-failed` while the
guest's own test loop reported the state. A normal full boot still reached
stage `0x107` with `calls=806`, `refused=0`.

Still missing: loader-side exception emulation beyond forwarding, handling
of EL1t/EL0 stack assumptions and KPTI/BHB vector-write configurations,
MMIO-style virtual-device backends beyond the hostcall facilities, and the
final audit/CI gates.  CI builds only the guest; the KO is built locally
against the DDK/KallRecon inputs.
