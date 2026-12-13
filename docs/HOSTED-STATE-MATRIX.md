# Hosted State Matrix

This matrix is the decision boundary for future guest patches and KPM loader changes.

## Ownership classes

- `GUEST_PRIVATE`: guest may implement and mutate it directly; it must not affect host-global state.
- `HOST_GLOBAL`: the real Android/GKI resource; guest can only request an operation through KPM.
- `SHARED_ARCH`: architectural CPU state whose value belongs to the currently running world; the switch stub must save/install/restore it.
- `HOST_LIFETIME`: KPM, task, notifier, timer, workqueue and memory ownership; guest cannot control it directly.

## State matrix

| State / operation | Owner | Delivery | Context | Phase-1 decision |
|---|---|---|---|---|
| Guest page-table tree construction | GUEST_PRIVATE | direct guest code | atomic/process as guest requires | keep in guest |
| Guest image/FDT/RAM mappings | GUEST_PRIVATE | direct guest code | early boot | keep, with fixed 39-bit/4K contract |
| Install guest TTBR1 root | SHARED_ARCH | hostcall id 3, KPM validates range/identity | atomic-safe | keep; never direct guest write to live host state |
| Host TTBR1 | SHARED_ARCH | switch save/restore | switch only | mandatory |
| Guest VBAR | SHARED_ARCH | switch install/restore | switch only | mandatory |
| Host VBAR | SHARED_ARCH | switch save/restore | switch only | mandatory |
| TPIDR_EL0/RO | SHARED_ARCH | switch save/restore | switch only | mandatory |
| TPIDR_EL1 | SHARED_ARCH | switch save/restore | switch only | mandatory |
| SP / SP_EL0 | SHARED_ARCH | explicit guest/host stack ownership | switch only | mandatory; probes cannot overwrite guest SP |
| DAIF physical IRQ mask | HOST_GLOBAL/SHARED_ARCH | guest IRQ intent hostcall; switch policy | atomic-safe | guest must not raw-unmask host IRQs |
| TCR_EL1 | SHARED_ARCH | prove compatible or save/install/restore | switch only | no implicit inheritance |
| SCTLR_EL1 | SHARED_ARCH | prove compatible or save/install/restore | switch only | no direct guest host write |
| MAIR_EL1 | SHARED_ARCH | prove compatible or save/install/restore | switch only | validate before guest entry |
| CPACR_EL1 | SHARED_ARCH | explicit FP/SIMD policy | switch only | guest FP/SIMD disabled until owned |
| TTBR0_EL1 | SHARED_ARCH | explicit contract | switch only | no implicit inheritance |
| FP/SIMD registers | SHARED_ARCH | Linux FPSIMD protocol or save/restore | process-only | disable guest use phase 1 |
| Guest logical timer/deadline | GUEST_PRIVATE | direct guest code | process/atomic as guest requires | guest computes deadline |
| Real host timer arm/cancel | HOST_GLOBAL | timer hostcall | process-only | KPM owns actual timer |
| Counter/frequency read | HOST_GLOBAL | read-only hostcall | atomic-safe if implemented | return signed/range-checked result |
| Guest IRQ pending bitmap | GUEST_PRIVATE | direct guest code | atomic-safe | keep private |
| Physical GIC/IRQ routing | HOST_GLOBAL | KPM/host service | IRQ-safe | no direct guest GIC access |
| IRQ injection/EOI | HOST_GLOBAL + guest shadow | explicit future ABI | IRQ-safe | not complete in current series |
| Console output | HOST_GLOBAL | atomic hostcall | panic-safe | must not sleep or allocate |
| Guest panic reason | HOST_GLOBAL | emergency hostcall/ledger | panic-safe | no normal console dependency |
| Physical contiguous block | HOST_GLOBAL/HOST_LIFETIME | KPM allocation and release | process-only | versioned descriptor and refcount needed |
| Guest slab/mm/scheduler/locks | GUEST_PRIVATE | direct guest code | guest context | keep native |
| CPU pinning | HOST_LIFETIME | KPM `kthread_bind` | init before wake | phase 1 CPU0 only |
| CPU_ON/OFF/SMP | HOST_GLOBAL | future hostcall | process-only | disabled phase 1 |
| Guest thread stop/reap | HOST_LIFETIME | KPM lifecycle | process-only | mandatory before reload/run |
| Panic notifier/work/timer cleanup | HOST_LIFETIME | KPM lifecycle | process-only | unregister/drain before free |

## Delivery rule

Every future operation must be assigned exactly one owner and one delivery mode before code is changed:

```text
owner = GUEST_PRIVATE  -> direct guest implementation
owner = SHARED_ARCH    -> switch-stub state contract
owner = HOST_GLOBAL    -> hostcall + KPM service
owner = HOST_LIFETIME  -> KPM lifecycle only
```

A hostcall must also declare:

```text
context = ATOMIC_SAFE | PROCESS_ONLY | PANIC_SAFE
may_sleep = true | false
reentrant = true | false
async = true | false
```

Unknown or unsupported operations return a negative status and are recorded. They must not fall through to a host-global action.
