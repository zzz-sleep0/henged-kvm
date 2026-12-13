# Hosted Guest System-State Contract

Status: design baseline for P0 switch.S work.

## Execution model

The guest is a trusted EL1 peer running on one pinned host kthread. The KPM switch stub is the only code allowed to change the active guest TTBR1/VBAR and to return to the host execution context. The first implementation supports one CPU only; CPU migration is forbidden while the guest is running.

The guest owns private page tables, guest memory, guest scheduler state, guest TLS and guest exception state. The host owns its current task, host page tables, host exception vectors, host per-CPU state, real IRQ/timer state and KPM lifecycle.

## State classes

| State | Owner while guest runs | Required handling |
|---|---|---|
| `TTBR1_EL1` | guest | save host, install validated guest root, restore host on every exit |
| `VBAR_EL1` | guest | save host, install guest vector, restore host before host C or host return |
| `TPIDR_EL1` | guest | save host and restore guest/host around every hostcall |
| `TPIDR_EL0` / `TPIDRRO_EL0` | guest | save and restore around every hostcall |
| `SP_EL0` | guest | save host, clear or install guest value deliberately, restore host |
| `SP` | current execution context | host stack for host C; guest stack only for guest; probe callbacks must not overwrite guest SP |
| `DAIF` | host/guest policy | guest IRQ enable is an ABI request; physical IRQ masking must not be changed by guest raw instructions |
| `TCR_EL1` | shared only after proof | first release must validate host/guest compatibility; otherwise save/install/restore |
| `MAIR_EL1` | shared only after proof | first release must validate compatibility; otherwise save/install/restore |
| `SCTLR_EL1` | shared only after proof | first release must validate MMU/cache/control compatibility; otherwise save/install/restore |
| `CPACR_EL1` | shared only after proof | guest FP/SIMD policy must be explicit; no guest use until context ownership is implemented |
| `TTBR0_EL1` | host/guest policy | must be explicitly documented; no implicit inheritance |
| FP/SIMD registers | host-owned unless transferred | guest must not use them until a save/restore or Linux FPSIMD ownership protocol exists |

## Entry invariants

Before `switch_host_enter` branches to guest:

1. Host x19–x30, SP, DAIF, VBAR, TTBR1, TPIDR state and SP_EL0 are saved.
2. `guest_ttbr` has passed the loader range and page-table validation.
3. Shared stub and the active guest entry are mapped at the same VA to the same PA in host and guest tables.
4. `guest_sp` points into the reserved guest block and is 16-byte aligned.
5. Probe calls have an explicit `IN_PROBE` state and cannot overwrite `guest_sp` or guest SP_EL0.
6. Guest vector and fault state are initialized before guest execution.
7. The guest is pinned to the selected host CPU.

## Hostcall invariants

A hostcall is synchronous and non-reentrant in the first release. The stub must:

1. capture guest call arguments and guest state;
2. switch to host TTBR1/VBAR/TLS/SP state;
3. call the host handler only in the host kthread context;
4. record exactly one ledger entry;
5. either restore the guest state or set an exit reason and return to the host caller;
6. never sleep from ctl0, panic notifier context, hard IRQ, softirq or a held spinlock.

Hostcall classes must eventually be declared in the ABI as `PROCESS_ONLY`, `ATOMIC_SAFE` or `IRQ_SAFE`, with explicit `MAY_SLEEP` and `REENTRANT` properties.

## Exit invariants

Guest exit, guest failure and KPM unload share one quiesce protocol:

```text
STOP_REQUESTED
  -> reject new ctl0 requests
  -> prevent new guest entry
  -> wake the parked guest thread
  -> wait for the guest thread to stop
  -> cancel/flush timer, IRQ and work callbacks
  -> unregister panic/notifier callbacks
  -> drain RCU readers/callbacks
  -> invalidate guest translations
  -> release guest page tables and shared mapping
  -> release the memory block
```

No resource may be freed while a guest page table, hostcall, notifier, timer or worker can still reference it.

## P0 acceptance checks

The P0 implementation is not ready for device execution until all of these have static evidence:

- C and assembly state offsets agree;
- all system-register reads/writes are listed in the contract;
- probe paths cannot alter the selected guest stack;
- guest thread pinning is visible before the first wake;
- no hostcall can sleep in ctl0 or panic context;
- KPM exit unregisters callbacks and stops/reaps the guest thread;
- guest and loader use one ABI version and one release manifest.
