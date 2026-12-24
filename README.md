# henged-kvm · vTEE v10

English · [简体中文开发指南](README.zh-CN.md)

**Start in [tests/vtee/](tests/vtee/).** The complete C11 prototype lives there. Run a timer test and trace one event through the model before changing anything. You can do this without root, a kernel module, a guest image or QEMU.

The long-term goal is to run stock QEMU, firmware and unmodified guests on ARM64 platforms without usable EL2. We want to describe virtual hardware through public interfaces and avoid dependencies on guest function addresses, private structure layouts or binary signatures.

**Today vTEE is a userspace model of explicitly submitted events.** Complete event coverage, host control over a running guest, memory isolation and exception routing remain open questions. vTEE is the project name and v10 is the model version. The tests establish neither hardware-backed security nor native guest performance.

## How the machine fits together

[Architecture and event sequences (中文)](docs/VTEE-ARCHITECTURE.zh-CN.md) · [Primary sources and code map (中文)](docs/VTEE-SOURCES.zh-CN.md) · [Hosted patch audit (中文)](docs/VTEE-HOSTED-AUDIT.zh-CN.md)

The design explores running both kernels at EL1 for trusted workloads. Ordinary computation would run directly on the CPU. Operations affecting shared hardware would produce guest-local effects. For example, masking guest interrupts should defer guest notification while the host keeps handling input. Performance and same-level control remain unproven.

| Proposed component | Responsibility | What runs in v10 |
|---|---|---|
| Stock QEMU | Configure the machine, RAM, firmware images and devices through the appropriate machine and KVM interfaces | A separate test observes QMP lifecycle events |
| Host module | Own /dev/kvm, VM and vCPU lifetimes, memory slots, scheduling and event routing | Userspace instance tests only, no KVM_RUN integration |
| Embedded vTEE | Interpret requests against advertised capabilities and maintain guest-local hardware state | C11 state transitions for explicit events |
| Stock EDK2 and guest OS | Use the same virtual hardware from boot onward without a guest agent | Synchronous event capture remains open |

The working path is **test caller → selected instance or endpoint → vTEE → reply and snapshot**. The timer example below tests state semantics. Event acquisition and execution resumption need separate validation.

## Run your first test

On Linux or Termux with pthreads, Clang and GNU Make, start at the repository root.

~~~sh
cd tests/vtee
make CC=clang check-claim
make CC=clang check
~~~

The first test checks 48 combinations of timer claim and completion. The second runs the local suite, including event ordering, local sockets, device permissions, concurrent senders and fault recovery. **Run the remaining commands from tests/vtee.**

## Follow an event through the architecture

Suppose a timer expires again while the consumer is still handling the first expiration. A single flag for both pending and active events could lose the second notification when the first completes.

~~~text
Owner selects an instance or logical endpoint
          │
          ├─ vt_submit()        explicit request
          ├─ vt_tick()          advance logical time
          └─ vt_console_push()  incoming byte
                       │
                       ▼
             Private state in vtee.c
                       │
          ┌────────────┴─────────────┐
          ▼                          ▼
   vtee_reply for this call     vt_report() snapshot
~~~

1. In [claim.c](tests/vtee/claim.c), `due()` sets the comparator and advances time until the event is pending.
2. In [vtee.c](tests/vtee/vtee.c), `VT_CLAIM_TIMER` marks that event active.
3. After rearming and a second expiration, `timer_active` and `timer_pending` can both be true.
4. `VT_COMPLETE_TIMER` retires the first claim. The second event remains deliverable. The test also checks that a different instance cannot complete the claim.

The caller supplies events, chooses their destination, advances the clock and serializes access. The core checks permissions, updates private state and returns a result. It has no polling thread or instruction translator. Connecting this model to a standard KVM interface and a guest execution environment remains future work.

## Find the code for your change

| Task | Read first | Focused check |
|---|---|---|
| Request arguments, results and permissions | [vtee.h](tests/vtee/vtee.h), `required()` and `vt_submit()` in [vtee.c](tests/vtee/vtee.c) | `make CC=clang check-profiles` |
| Timers and wait deadlines | [clock.c](tests/vtee/clock.c), [wait.c](tests/vtee/wait.c) | `make CC=clang check-clock check-wait` |
| Input arriving after instance teardown | [io.c](tests/vtee/io.c), [instances.c](tests/vtee/instances.c) | `make CC=clang check-io` |
| Logical CPUs, IPIs and group resets | [smp.c](tests/vtee/smp.c), [smp-test.c](tests/vtee/smp-test.c) | `make CC=clang check-smp` |
| Diagnosing and retiring inconsistent groups | [smp.c](tests/vtee/smp.c) / [health.c](tests/vtee/health.c), [smp.h](tests/vtee/smp.h) | `make CC=clang check-health` |
| When an event must affect computation | Correct and deliberately late paths in [flow.c](tests/vtee/flow.c) | `make CC=clang check-flow` |

The four-slot instance manager and eight-endpoint group are separate test models. Group access is serialized under an external lock. These limits do not describe a machine running four guests with eight physical cores each.

## Where to contribute next

**Suggested first PR — define what happens to queued input across reset.** The `delayed_io()` test in [io.c](tests/vtee/io.c) already covers closing and reopening an instance. An ordinary reset preserves the handle generation. The caller still owns the external queue.

1. Write a failing test that queues byte A, resets the same instance before reading A, then sends B.
2. Specify the reset boundary and stale-input policy in the adapter. Preserve queued input across an ordinary pause and resume.
3. Show that the new session receives only B, a second instance is unaffected and the dropped input has a recorded reason. This policy is proposed work.

Two follow-up areas deserve attention.

- **Align instance and endpoint lifecycles.** Define which endpoints a reset, shutdown, revocation or slot reuse affects. Test a secondary-initiated reset with a pending IPI and a separate healthy instance.
- **Extend behavioral comparisons.** Choose one gap in the [42-patch audit](docs/VTEE-HOSTED-AUDIT.zh-CN.md). Document the input, expected state, rejection conditions and a counterexample. Compare implementations only over shared semantics. Keep Linux-specific boot and scheduler details in compatibility notes.

## Before submitting

~~~sh
make CC=clang check
make prepare-release
make CC=clang check-release
python3 report.py --skip-qmp
~~~

The reference suite uses Python 3, Git and sha256sum. The preparation step checks the local cache and Git history first, then downloads missing files from a pinned Hosted Linux v0.3.0 commit and verifies their hashes. Reporting also uses llvm-nm and llvm-size. Skipping QMP yields a `partial` report.

For the full report, supply an AArch64 QEMU binary and EFI firmware.

~~~sh
QEMU=/path/to/qemu-system-aarch64 BIOS=/path/to/code.fd python3 report.py
~~~

Read `.build/report/acceptance.md` or `.build/report/acceptance.json`. The QMP test observes pause, resume, reset and shutdown on a diskless TCG instance. Include the checks you ran, omissions and differences from the reference behavior in your PR.

[Architecture and evidence (中文)](docs/VTEE-ARCHITECTURE.zh-CN.md) · [API and model history (中文)](tests/vtee/README.md) · [Historical backend guide](https://github.com/zzz-sleep0/henged-kvm/blob/8df27091b9e61faa243d6ba4725bb096ddf346a0/README.md) · [License](COPYING)
