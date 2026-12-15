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
| TPIDR_EL0/RO | SHARED_ARCH | switch save/restore | switch only | mandatory |
| TPIDR_EL1 | SHARED_ARCH | switch save/restore | switch only | mandatory |
| SP / SP_EL0 | SHARED_ARCH | explicit guest/host stack ownership | switch only | mandatory; probes cannot overwrite guest SP |
| DAIF physical IRQ mask | HOST_GLOBAL/SHARED_ARCH | guest-private logical mask; loader arms physical I after TRACE 1; host IRQs handed to loader | atomic-safe | guest owns no physical host IRQ policy |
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
| Counter/frequency read | HOST_GLOBAL | read-only hostcall | atomic-safe | return signed/range-checked result |
| Guest IRQ pending bitmap | GUEST_PRIVATE | consumed at IDLE | atomic-safe | timer bit only |
| Physical GIC/IRQ routing | HOST_GLOBAL | loader-owned VBAR forwards to the guest IRQ entry, which hands host IRQ to loader; GICv3 CPUIF capability disabled; loader/host service | IRQ-safe | no direct guest GIC access |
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
