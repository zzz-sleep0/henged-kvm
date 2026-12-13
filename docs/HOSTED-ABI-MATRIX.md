# Hosted ABI Call Matrix

| ID | Name | Owner boundary | Context | Sleep | Reentrant | Phase-1 status |
|---:|---|---|---|---:|---:|---|
| 0 | STAGE_OLD | diagnostic | ATOMIC_SAFE | no | no | keep, diagnostic only |
| 1 | HELLO | diagnostic | ATOMIC_SAFE | no | no | keep |
| 2 | FAULT | guest failure | PANIC_SAFE | no | no | keep |
| 3 | SET_TTBR | shared architecture | ATOMIC_SAFE | no | no | keep, validate PA and same-VA mappings |
| 4 | IDLE | scheduler handoff | PROCESS_ONLY | yes | no | prototype; must be pinned and lifecycle-aware |
| 5 | YIELD | scheduler handoff | PROCESS_ONLY | yes | no | prototype; must be pinned and lifecycle-aware |
| 6 | TRACE | diagnostic | ATOMIC_SAFE | no | no | temporary boot trace |
| 16 | STAGE | diagnostic | ATOMIC_SAFE | no | no | keep, diagnostic only |
| 17 | EXIT | guest lifecycle request | PROCESS_ONLY | no | no | KPM must serialize with stop/reap |
| 18 | TIME | host timer service | ATOMIC_SAFE | no | no | incomplete until counter/deadline semantics exist |
| 19 | IRQ_SET | host IRQ ownership | ATOMIC_SAFE | no | no | policy fence, not full IRQ virtualization |
| 20 | CONSOLE | host output | PANIC_SAFE | no | restricted | declared but loader/guest console path incomplete |
| 21 | SMP_CPU | host CPU lifecycle | PROCESS_ONLY | yes | no | disabled in phase 1 |
| 22 | TIMER | host timer arm/cancel | PROCESS_ONLY | yes | no | not complete |
| 23 | MEMORY | host memory allocation | PROCESS_ONLY | yes | no | not complete |
| 24 | RESET | host lifecycle | PROCESS_ONLY | implementation-defined | no | must not reset Android host |
| 25 | FAIL | guest fatal exit | PANIC_SAFE | no | no | guest ABI exists; KPM reap incomplete |
| 0xffff | EXIT_OLD | legacy guest exit | ATOMIC_SAFE | no | no | preserve for existing images |

## ABI rules

- IDs 0–6 and `0xffff` are stable and cannot be reused.
- Call 25 is `FAIL`; `LAST` is 26 in the cleaned ABI.
- Any pointer argument must identify whether it is guest VA, host VA or PA.
- A negative return is refusal/unavailability, not permission to retry blindly.
- A panic-safe call cannot allocate, sleep, take an uncertain lock or depend on a normal console.
- A process-only call cannot be invoked from IRQ, softirq, panic or ctl0 RCU context.
- An asynchronous call requires an explicit reference/lifetime token and completion protocol.
