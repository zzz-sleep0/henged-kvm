# Hosted guest patch series

The guest kernel patch series was consolidated on 2026-12-16. The final
series keeps only loader-environment/low-level adaptation patches separately;
the guest-side execution-trap and hardware-state layers are integrated into
0029 and 0030. Patches 0031 and 0032 extend the second layer.

## Low-level adaptation (0001-0028)

| Patch | Purpose |
|---|---|
| `0001-hosted-entry.patch` | Hosted entry and initial mapping contract |
| `0002-hosted-safe-pagetables.patch` | Safe page-table construction and TTBR handoff |
| `0003-hosted-yield.patch` | Yield/idle points and hostcall-entry plumbing |
| `0004-hosted-abi.patch` | Single hostcall gate and ABI header |
| `0005-hosted-machine-layer.patch` | Hosted machine layer and platform boundary |
| `0006-hosted-guest-death.patch` | Reboot/poweroff/panic/fault terminal paths |
| `0007-hosted-irq-paths.patch` | Exception entry/exit and physical IRQ path plumbing |
| `0008-hosted-boot-memory.patch` | Guest boot memory registration |
| `0009-hosted-irq-work.patch` | Single-CPU IRQ work handling |
| `0010-hosted-irq-stack-init.patch` | IRQ stack setup under hosted mode |
| `0011-hosted-early-page-budget.patch` | Early page-table budget/layout |
| `0012-hosted-boot-console.patch` | Early boot console transport |
| `0013-hosted-entry-probe.patch` | Bounded entry probe |
| `0014-hosted-kconfig-isolation.patch` | Hosted Kconfig isolation |
| `0015-hosted-firmware-stubs.patch` | Link-time stubs for disabled firmware |
| `0016-hosted-4k-phys-map.patch` | 4 KiB physical mapping support |
| `0017-hosted-vmemmap-4k.patch` | 4 KiB vmemmap support |
| `0018-hosted-host-irq.patch` | Physical host IRQ handoff |
| `0019-hosted-spin-event.patch` | Task/event trace hook |
| `0020-hosted-vbar-forwarding.patch` | VBAR forwarding |
| `0021-hosted-vhw-query.patch` | Hosted virtual-hardware presence query |
| `0022-hosted-hvc-console.patch` | Hosted HVC console front-end |
| `0023-hosted-physical-irq-ownership.patch` | Physical IRQ ownership in exception paths |
| `0024-hosted-instrumentation.patch` | Boot/syscall trace markers |
| `0025-hosted-ttbr0-physical.patch` | TTBR0 physical-address handling |
| `0027-hosted-no-ipi.patch` | Single-vCPU IPI fail-closed behavior |
| `0028-hosted-pstate-a-mask.patch` | Hide host-owned PSTATE.A/F from guest state |

## Integrated patches

| Patch | Purpose |
|---|---|
| `0029-hosted-emuel2-exec.patch` | Wave 1: route execution-flow EL2 traps (WFI/WFE/WFET/WFIT and HVC/SMC) through `emuel2_*` loader calls, with the hosted SMCCC frame ABI and strict executable-section trap audit |
| `0030-hosted-emuel2-state.patch` | Wave 2: integrated hardware-state layer (hosted time/timer, IRQ state ownership, GIC CPU-interface/feature state, debug/PMU-adjacent CPU state, MPAM) |
| `0031-hosted-state-and-local-operations.patch` | Per-vCPU events, exception return gate, timed waits and local maintenance through Hosted ABI |
| `0032-hosted-cycle-counter.patch` | Route ARM64 get_cycles through the existing Hosted counter when the native timer driver is absent |
| `0033-hosted-console-rx.patch` | Console input |
| `0034-hosted-console-wakeup.patch` | Wake the hvc console on input |
| `0036-virtio-hosted.patch` | Shared transport for virtio-blk and virtio-net |
| `0037-hosted-vcpu-events.patch` | Per-CPU IRQ masks, clock events and Hosted IPI delivery |
| `0038-hosted-secondary.patch` | Eight-CPU DT, private call gates and secondary startup on the guest swapper root |
| `0039-hosted-switch-pages.patch` | Map 32 independent switch pages using the bootstrap page list |
| `0040-hosted-wfe-ipi.patch` | Receive pending IPIs during IRQ-enabled WFE and WFET waits |
| `0041-hosted-idle-rcu.patch` | Enter Linux idle context for the hosted wait and dispatch events after RCU resumes |
| `0042-hosted-text-sync.patch` | Synchronize patched instructions on the VM’s host CPUs through the ICACHE hostcall |
| `0043-hosted-resched.patch` | Observe urgent remote reschedule requests at ARM64 preemption points even before IPI delivery |
| `0044-hosted-boot-clock.patch` | Seed Linux wall time from the read-only Hosted realtime clock before mounting the root filesystem |
| `0045-hosted-gpu-model.patch` | Optional per-open snapshot of the Android GPU model |
| `0046-kgsl-info.patch` | Read-only KGSL device property probe |
| `0047-kgsl-native.patch` | [Live KGSL](HOSTED-KGSL.md) operations, Guest-owned buffer pages, mmap and submission |
| `0048`–`0052` | Guest DMA-BUF, DMA heap, scanout, allocation and vblank |
| `0053`–`0055` | Batched KGSL submissions, input and allocation limits |
| `0056-hosted-gpu-ring.patch` | [Shared KGSL ring](HOSTED-KGSL-TRUSTED-PASSTHROUGH.md) negotiation, group publication and completion |
| `0057` | Display probe backoff |
| `0058`–`0059` | Shared KGSL retirement hints and asynchronous Guest sync files |
| `0060` | Platform device for the Hosted KMS card |
| `0061` | Shorter flip polling interval and adaptive input polling |
| `0062` | DRM render node for the Hosted display |
| `0063` | Android display refresh rate for the Guest KMS mode and vblank timer |
| `0064` | Preserve loader-provided switch page addresses when they overlap the Guest RAM number range |
| `0065` | Reuse exact KGSL timestamp completions across later submissions on the same file and context |

Numbers 0026 and 0035 remain unused after retiring the private block and
network drivers. Apply all remaining patches in filename order.

The old scattered patches 0006/0007/0008/0010/0011/0015/0033/0035/0040 are
not present as separate files; their net state changes are contained in
`0030-hosted-emuel2-state.patch`. Old 0041 is `0029`.

## Legacy-number mapping

| Old | New |
|---|---|
| 0001-0005 | 0001-0005 |
| 0006, 0007, 0008, 0010, 0011, 0015, 0033, 0035, 0040 | 0030 |
| 0009 | 0006 |
| 0012 | 0007 |
| 0013 | 0008 |
| 0014 | 0009 |
| 0016 | 0010 |
| 0017 | 0011 |
| 0018 | 0012 |
| 0019 | 0013 |
| 0020 | 0014 |
| 0021 | 0015 |
| 0022 | 0016 |
| 0023 | 0017 |
| 0024 | 0018 |
| 0025 | 0019 |
| 0026 | 0020 |
| 0027 | 0021 |
| 0028 | 0022 |
| 0029 | 0023 |
| 0030 | 0024 |
| 0031 | 0025 |
| 0032 | retired |
| 0034 | 0027 |
| 0039 | 0028 |
| 0041 | 0029 |
