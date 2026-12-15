# Hosted call contract

Each synchronous call reaches the pinned worker on the host stack with the
host translation and vector state installed. No call is reentrant. Only
IDLE and YIELD may sleep. The guest never calls those from its IRQ handler.
The control interface submits work separately under RCU.

| ID | Request | Arguments | Result or effect |
|---:|---|---|---|
| 0 | STAGE_OLD | Stage | 0x46 verifies the final root and closes the boot switch service |
| 1 | HELLO | Probe | 0x600d |
| 2 | FAULT | Legacy ESR, FAR, ELR in x2 through x4 | Terminal fault, normalized into the three ledger argument slots |
| 3 | SET_TTBR | Root PA | Boot only, validate image, FDT and four shared pages, acknowledge with 0x47545442 or exit rejected |
| 4 | IDLE | Requested maximum ns, 0 selects 20 ms | Sleep capped by one deadline and a 20 ms request limit, return event bits |
| 5 | YIELD | None | Request a 1 ms sleep, pending timer preserved |
| 6 | TRACE | Boot checkpoint | Update progress; may return HOSTED_EVENT_SPIN for a no-hostcall spin or HOSTED_EVENT_VHW for the guest vhw query test |
| 16 | STAGE | Boot stage | Update progress |
| 17 | EXIT | Reason | Finish the guest |
| 18 | TIME | 0 counter, 1 realtime, 2 frequency | Virtual counter ticks, optional Unix ns, or ticks per second |
| 19 | IRQ_SET | 0 or 1 | Legacy notification, no physical mask change |
| 20 | CONSOLE | Guest VA and length | Bounded copy of guest console bytes; invalid length or unreadable VA returns EINVAL |
| 21 | SMP_CPU | CPU and entry | EPERM |
| 22 | TIMER | Relative ns, zero cancels | Replace the single software deadline, no physical timer programming |
| 23 | MEMORY | Bytes and flags | EPERM |
| 24 | RESET | Reboot or poweroff | End the guest, leave the phone running |
| 25 | FAIL | Fatal reason | Unwind to the worker without resuming the guest |
| 27 | HOST_IRQ | Physical IRQ trap | Guest IRQ entry hands a host IRQ to the loader; the loader services it, clears physical I, and resumes or stops the guest |
| 28 | VHW | Device id (memory=0, time=1, timer=2, console=3, irq=4) | 0 while present, EPERM while denied/revoked, EINVAL outside 0..4 |
| 0xffff | EXIT_OLD | Legacy reason | Terminal probe exit |

## Return values and timing

IDs 0 through 6 and 0xffff are stable. LAST is 29. Unknown calls return
HOSTED_ENOSYS. The negative codes in the ABI are distinct from Linux errno.
Each call records its signed return value once. Positive payloads count as
success. A failure report accepted by the worker can have a zero ABI result
and a failed operation status.

TIMER accepts up to 2,147,483,647 ns. It rounds up to a counter tick and
leaves an existing deadline intact on a range error. IDLE consumes a due
deadline once and returns HOSTED_EVENT_TIMER. The host scheduler can wake
late. The guest handles the event with its logical IRQ mask set and supplies
a kernel-mode register frame for tick accounting. TIME reads cannot invoke
callbacks. The guest's direct delay loops use a software busy loop; kernel
CNTFRQ/CNTVCT direct reads and CNTKCTL writes are compiled out, and the vDSO
does not read the architectural counter. HOST_IRQ is a physical host IRQ trap
used by the guest after TRACE 1; it is not a guest-controlled virtual IRQ
injection path.
When module parameter `guest_spin` is set, TRACE 1 returns
`HOSTED_EVENT_SPIN` and the guest loops without another hostcall; the next
host IRQ can then force a stop.
When module parameter `guest_vhw` is set, TRACE 1 returns
`HOSTED_EVENT_VHW`; the guest test loop checks raw TIME access and the VHW
query for every other device, reports a denied device through TRACE
(`0x200` for TIME, `0x100 + dev` for a query), and fails. `deny` sets the
same presence bit as `revoke` but does not force a guest exit; subsequent
hostcalls for that device return EPERM.

STOP is checked at every hostcall and every host IRQ handoff. At a hostcall
a terminal guest reason takes precedence over a simultaneous host stop.
Terminal paths clear the software deadline.
The diagnostic ring has one writer, keeps the latest 128 records and skips
entries that change while a reader copies them. The separately retained
progress field is a diagnostic snapshot and may advance between status reads.
