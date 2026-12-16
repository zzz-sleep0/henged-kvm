# Hosted State Matrix

This matrix is the decision boundary for future guest patches and KO loader changes.

## Ownership classes

- `GUEST_PRIVATE`: guest may implement and mutate it directly; it must not affect host-global state.
- `HOST_GLOBAL`: the real Android/GKI resource; guest can only request an operation through the loader.
- `SHARED_ARCH`: architectural CPU state whose value belongs to the currently running world; the switch stub must save/install/restore it.
- `HOST_LIFETIME`: loader, task, notifier, timer, workqueue and memory ownership; guest cannot control it directly.

## State matrix

| State / operation | Owner | Delivery | Context | Phase-1 decision |
|---|---|---|---|---|
| Guest page-table tree construction | GUEST_PRIVATE | direct guest code | atomic/process as guest requires | keep in guest |
| Guest image/FDT/RAM mappings | GUEST_PRIVATE | direct guest code | early boot | keep, with fixed 39-bit/4K contract |
| Install guest TTBR1 root | SHARED_ARCH | hostcall id 3, loader validates range/identity | atomic-safe | boot roots only |
| Host TTBR1 | SHARED_ARCH | switch save/restore | switch only | mandatory |
| Guest VBAR | SHARED_ARCH | loader-forwarding vector; original guest vector entries reached through fixed stubs | switch/exception entry | loader-owned; saved VBAR checked at hostcalls |
| Host VBAR | SHARED_ARCH | switch save/restore | switch only | mandatory |
| WFE/WFI/WFET/WFIT and other KVM WFx traps | HOST_GLOBAL execution control | guest source enters `emuel2_wfe()`/`emuel2_wfi()`; loader applies the DDK 6.1 `kvm_handle_wfx()` split; raw WFx rejected by the executable-section audit | atomic-safe yield; WFI only from fatal/park paths | wave 1 execution-flow trap conversion |
| HVC/SMC | HOST_GLOBAL execution control | guest C wrappers enter `emuel2_smccc_call()` with an arm64 SMCCC frame; loader validates the frame and returns the unsupported-service result | atomic-safe | wave 1 conversion; no raw HVC/SMC in guest text |
| Early/idmap WFx loops | GUEST_PRIVATE early boot | compiled out under CONFIG_HOSTED (no loader call exists yet) | before __hosted_entry | single-vCPU profile; audit must still see zero raw WFx |
| TPIDR_EL0/RO | SHARED_ARCH | switch save/restore | switch only | mandatory |
| TPIDR_EL1 | SHARED_ARCH | switch save/restore | switch only | mandatory |
| SP / SP_EL0 | SHARED_ARCH | explicit guest/host stack ownership | switch only | mandatory; probes cannot overwrite guest SP |
| DAIF physical IRQ mask | HOST_GLOBAL | guest-local logical mask in memory; loader clears physical I on every return after TRACE 1 (including HOST_IRQ); guest returns force I=0 and A/F=1; entry hides A/F from saved guest pstate | atomic-safe | guest cannot retain host IRQs masked; SError/FIQ stay host-owned and user signal frames remain valid |
| TCR_EL1 | SHARED_ARCH | entry checks and switch save/restore | switch only | switch explicitly |
| SCTLR_EL1 | SHARED_ARCH | entry checks and switch save/restore | switch only | no direct guest host write |
| MAIR_EL1 | SHARED_ARCH | entry checks and switch save/restore | switch only | check AttrIndx 0 and save/restore |
| CPACR_EL1 | SHARED_ARCH | explicit FP/SIMD policy | switch only | guest FP/SIMD disabled until owned |
| TTBR0_EL1 | SHARED_ARCH | explicit contract | switch only | switch explicitly |
| FP/SIMD registers | SHARED_ARCH | host+guest Q0-Q31/FPCR/FPSR save/restore; guest initial state zeroed | switch only | guest userspace SIMD supported; guest SVE/SME and kernel-mode NEON disabled |
| PSTATE.PAN | SHARED_ARCH | switch save/restore via the PAN register; guest initial state cleared | switch only | host/guest privileged-access policy isolated |
| PSTATE.DIT and SSBS | SHARED_ARCH | switch save/restore via the DIT/SSBS registers; guest initial state cleared | switch only | guest timing/speculation controls do not leak to host |
| ICC_SRE_EL1 | SHARED_ARCH | switch save/restore; guest GICv3 CPUIF capability disabled | switch only | host GIC CPU interface state preserved even if guest code regresses |
| Guest logical timer/deadline | GUEST_PRIVATE | guest clockevent and worker deadline | atomic-safe | one pending event per image |
| Real host timer arm/cancel | HOST_GLOBAL | worker sleep | process-only | no direct timer register access |
| Counter/frequency read | HOST_GLOBAL | HOSTED_CALL_TIME; guest direct CNTFRQ/CNTVCT reads and CNTKCTL writes are compiled out; vDSO hardware-counter path compiled out | atomic-safe | software time/counter only |
| CNTKCTL_EL1 and guest timer controls | HOST_GLOBAL | no guest register write; guest uses software clocksource/clockevent and loader timer hostcalls | atomic-safe | direct guest access removed |
| FPMR (FEAT_FPMR / FP8) | HOST_GLOBAL | guest feature and HWCAP disabled; kernel FPMR reads/writes compiled out | switch/context | no guest FPMR ownership |
| OS lock (OSLAR_EL1/OSDLR_EL1) | HOST_GLOBAL | guest clear_os_lock is a no-op under CONFIG_HOSTED | boot/debug | no guest debug-lock write |
| MPAM (MPAMIDR_EL1, MPAM1/MPAM0/MPAMSM_EL1) | HOST_GLOBAL | guest MPAM capability is forced off under CONFIG_HOSTED; all MPAM reads/writes in CPU feature and CPU-info paths are compiled out | boot/context | host owns memory-system partitioning state; guest image audit rejects MPAM |
| Guest IRQ pending bitmap | GUEST_PRIVATE | consumed at IDLE | atomic-safe | timer bit only |
| Physical GIC/IRQ routing | HOST_GLOBAL | loader-owned VBAR forwards IRQ/FIQ entries to the guest handoff trampoline; loader services the host IRQ and clears physical I before resuming; GICv3 CPUIF and GICv5 probe disabled | IRQ-safe | IRQ entry is context/handoff only; no direct guest GIC access |
| IRQ injection/EOI | HOST_GLOBAL + guest shadow | host IRQ handoff only; explicit virtual injection ABI future | IRQ-safe | not complete in current series |
| Console output | HOST_GLOBAL | hostcall to loader console | process-only | implemented; loader owns the sink |
| Guest panic reason | HOST_GLOBAL | emergency hostcall/ledger | panic-safe | no normal console dependency |
| Physical contiguous block | HOST_GLOBAL/HOST_LIFETIME | loader allocation and release | process-only | versioned descriptor and refcount needed |
| Guest slab/mm/scheduler/locks | GUEST_PRIVATE | direct guest code | guest context | keep native |
| CPU pinning | HOST_LIFETIME | loader CPU0 workqueue (`queue_work_on(0)`) | init before wake | phase 1 CPU0 only |
| CPU_ON/OFF/SMP | HOST_GLOBAL | single vCPU only; no IPI controller; any guest IPI request fails closed | process-only | disabled phase 1 |
| Guest thread stop/reap | HOST_LIFETIME | loader lifecycle | process-only | mandatory before reload/run |
| Panic notifier/work/timer cleanup | HOST_LIFETIME | loader lifecycle | process-only | no notifier or async timer registered |
| Virtual hardware presence ledger | HOST_GLOBAL | loader control/status; guest queries via HOSTED_CALL_VHW | process-only | memory/time/timer/console/irq bits; populate/reset restore, deny controls access, revoke is terminal |
| Virtual device access control | HOST_GLOBAL | hostcall-to-device mapping; denied calls return EPERM | atomic-safe | deny marks without exit, guest query observes the bit |
| Forced reset/revoke exit | HOST_LIFETIME | force flag checked at hostcall or host IRQ handoff | process-only | no guest cooperation; reset repopulates and re-enters, revoke is terminal |
| Guest vector forwarding stubs | GUEST_PRIVATE | loader vector saves x16/x17, branches to 16 stubs; stubs restore and enter original vectors | exception entry | fixed 16-byte stride; loader resolves hosted_vec_stubs |
| Guest real-hardware register audit | HOST_GLOBAL | image scan rejects GIC, generic-timer, FPMR, OS-lock and MPAM MRS/MSR in text and embedded vDSO | CI gate | `scripts/check-hosted-hardware.py` |
| EL2 execution-trap audit | HOST_GLOBAL | strict image scan covers `.text`, `.init.text`, `.idmap.text` and vDSO for raw WFI/WFE/WFET/WFIT/HVC/SMC | CI gate | `scripts/audit-hosted-image.py` (fails the build on any hit) |

## Delivery rule

Every future operation must be assigned exactly one owner and one delivery mode before code is changed:

```text
owner = GUEST_PRIVATE  -> direct guest implementation
owner = SHARED_ARCH    -> switch-stub state contract
owner = HOST_GLOBAL    -> hostcall + loader service
owner = HOST_LIFETIME  -> loader lifecycle only
```

A hostcall must also declare:

```text
context = ATOMIC_SAFE | PROCESS_ONLY | PANIC_SAFE
may_sleep = true | false
reentrant = true | false
async = true | false
```

Unknown or unsupported operations return a negative status and are recorded. They must not fall through to a host-global action.
