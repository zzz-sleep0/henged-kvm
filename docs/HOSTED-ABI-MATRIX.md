# Hosted call contract

Each synchronous call reaches the pinned worker on the host stack with the
host translation and vector state installed. No call is reentrant. IDLE,
YIELD and the EL2-trap emulation WFI call may sleep or reschedule; WFI is
only reached from fatal/park paths in the current profile.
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
| 18 | TIME | 0 counter, 1 realtime, 2 frequency | Counter ticks, read-only Unix ns for boot, or ticks per second |
| 19 | IRQ_SET | 0 or 1 | Virtual delivery gate independent of physical DAIF |
| 20 | CONSOLE | Guest VA and length | Bounded copy of guest console bytes; invalid length or unreadable VA returns EINVAL |
| 21 | SMP_CPU | CPU and entry | EPERM |
| 22 | TIMER | Relative ns, zero cancels | Replace the single software deadline, no physical timer programming |
| 23 | MEMORY | Bytes and flags | EPERM |
| 24 | RESET | Reboot or poweroff | End the guest, leave the phone running |
| 25 | FAIL | Fatal reason | Unwind to the worker without resuming the guest |
| 27 | HOST_IRQ | Physical IRQ trap | Guest IRQ entry hands a host IRQ to the loader; the loader services it, clears physical I, and resumes or stops the guest |
| 28 | VHW | Device id (memory=0, time=1, timer=2, console=3, irq=4, block=5, net=6) | 0 while present, EPERM while denied/revoked, EINVAL outside 0..6 |
| 30 | EMUEL2_WFE | Deadline, timed flag | Consume SEV or yield unless the wait is over |
| 31 | EMUEL2_WFI | Deadline, timed flag | Bounded wait, never claims the timer |
| 32 | EMUEL2_SMCCC | Guest VA of `hosted_emuel2_smccc_frame` | Loader copies/validates the frame and fills result/quirk state; unsupported calls return x0 = `SMCCC_RET_NOT_SUPPORTED` |
| 33 | EVENT_POLL | Logical IRQ enable | Claim eligible timer, console RX and VirtIO events |
| 34 | EVENT_EOI | Timer bit | Retire one active event, reject duplicate EOI |
| 35 | TLBI | None | Reuse local EL1 invalidation at both switch edges |
| 36 | ICACHE | None | Local IALLU on the pinned CPU |
| 37 | SEV | None | Set the single-vCPU event latch |
| 38 | CONSOLE_RX | None | Nonblocking read, 0 for empty, byte + 1 for input. The ledger redacts the byte. |
| 40 | VIRTIO | op, slot, argument | [Hosted transport](HOSTED-VIRTIO.md) discovery, feature negotiation, queue setup and notification |
| 41 | IPI | target vCPU, Linux IPI number, zero | Route an interrupt within this VM |
| 42 | GPU_MODEL | operation, session, index | Optional read-only model string or KGSL information snapshot |
| 43 | GPU | operation, request page GPA, allocation list GPA | [KGSL session](HOSTED-KGSL.md). PROBE returns the protocol version. Other operations return zero or a negative Linux errno. |
| 0xffff | EXIT_OLD | Legacy reason | Terminal probe exit |

## Return values and timing

IDs 29 and 39 are retired. IDs 0 through 6 and 0xffff are stable. The current highest assigned ID is 43.
`HOSTED_CALL_LAST` is 44. Unknown calls return HOSTED_ENOSYS. GPU operations use Linux errno to let the Guest driver report ordinary device errors. Other call families keep their own result contracts.
IDLE and EVENT_POLL may return timer (bit 0), console RX (bit 3) and VirtIO (bit 5)
together. RX wakes khvcd and does not require EOI. Only a timer claim
sets active. The RX queue retains its bytes until the driver consumes them.

Each call records its signed return value once except for console input data. Positive payloads count as
success. A failure report accepted by the worker can have a zero ABI result
and a failed operation status.

## EL2-trap emulation call points (wave 1)

The guest has no EL2. KVM operations that would trap to HCR_EL2/MDCR_EL2 are
therefore explicit loader calls, named with the `emuel2_` prefix:

- `emuel2_wfe()` / `emuel2_wfi()` replace the central `wfe()`/`wfi()` and
  cmpwait paths. The loader implements the DDK 6.1 `kvm_handle_wfx()` split:
  WFE is a scheduler yield, WFI waits for the next event. Raw WFx is rejected
  by the executable-section audit.
- `emuel2_smccc_call()` passes a stack frame to the loader. The frame carries
  HVC/SMC kind, SMCCC v1.1/v1.2, x0..x17 args, result slots and quirk state.
  The C wrappers behind `__arm_smccc_smc()`/`__arm_smccc_hvc()` and
  `arm_smccc_1_2_*()` accept the existing SMCCC callers without executing raw
  HVC/SMC. The current profile exposes no firmware/PSCI service, so the
  loader returns the unsupported-service result instead of touching host
  firmware.
- Early-boot/idmap WFx loops are compiled out under CONFIG_HOSTED. They run
  before a loader call is available and are unreachable with the single-vCPU
  hosted profile.

TIMER accepts up to 2,147,483,647 ns. It rounds up to a counter tick and
leaves an existing deadline intact on a range error. Expiry latches a pending bit.
IDLE and EVENT_POLL claim it once. The loader publishes a hint at shared
offset 0x1ea0 so the return-to-user path normally avoids a world switch.
The handler uses the actual user frame, or a synthetic idle frame, and
sends EVENT_EOI before IRQ exit. A new expiry can wait behind an active
event. A pure user loop without polling points can still delay the guest
tick. Host IRQs can still return control to the loader.
WFxT takes an absolute TIME counter value with the timed flag set to one.
TIME reads cannot invoke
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
