# Legacy KernelPatch runtime

> Retired historical implementation. This path did not reach the current KO
> milestone and is not part of the current build or runtime path. Use
> `loader/ko-hosted` for the active implementation.

This document describes the implementation in `loader/kpm-hosted`. The
[current KO](../README.md) has a separate control interface. The KPM and
its external memory provider are outside the KO build.

## Runtime model

The guest builds its own page tables. A shared, page-aligned trampoline
switches between the two kernels. The loader checks the image, device tree
and shared mappings before accepting each early TTBR1 change. The guest
keeps its local IRQ mask in memory. The host retains the physical IRQs.

A pinned worker services synchronous calls, holds one timer deadline and
sleeps with host state restored. The guest polls for expired events in the
idle loop and between normal initcalls. A busy loop that never calls back can
block host IRQs, stall ticks and prevent stop or unload. This legacy KPM
milestone has no forced preemption, physical IRQ forwarding, guest SMP or
userspace image; the KO path now has the guest-hosted IRQ handoff.

The split between switch state and event delivery draws on the design in
[AFK-surf/xnulinux](https://github.com/AFK-surf/xnulinux/tree/88decfe85160f39afa5c5f612212808c865b4c05/xnu-ko).
This implementation uses Linux clockevents and a single cooperative vCPU.

## Control protocol

The loader expects an EL1 host with 39-bit VA and 4 KiB pages, CPU0 online,
and a 2 MiB-aligned contiguous block of at least 160 MiB. The first 128 MiB
are reserved for the loader and image. The rest is guest RAM. The external
`kpm-grabmem` provider must hold the block for the loader's entire lifetime.
The loader reads Image, guest.dtb and System.map from
`/sdcard/Download/DSH-Go/guest/` at module initialization.

Commands are exact strings. Serialize control, load and unload operations.
A zero return from a submission means the worker accepted a request. Only
`state=done` reports its result. Use a resident user buffer for status or
read the status line in the host log.

| Control | Effect |
|---|---|
| `dry` | Prepare and inspect the minimal switch mappings |
| `linux` or `linux dry` | Prepare and inspect the image mappings |
| `run` | Enter the short HELLO and EXIT probe |
| `linux run` | Enter the guest once, consuming the in-memory image |
| `status` or `linux status` | Snapshot state, operation, progress and cumulative call count |
| `stop` or `linux stop` | Cancel queued work or request termination at a hostcall |

The final status includes `rc`, `exit`, `arg0` and `consumed`. A consumed
image must be loaded afresh. Progress survives TIME traffic that can rotate
the 128-record ledger. The trace codes identify sites, so they can occur
out of numerical order.

| Progress | Last site reached |
|---|---|
| `0xa1`, `0xa2` | Host and guest mapping probes |
| `0x46` | Guest reports the final early root, check exit for rejection |
| `6`, `7` | Before and after guest IRQ setup |
| `8`, `9` | Before timekeeping and after time initialization |
| `10` | Logical IRQs enabled |
| `15` | About to enter rest_init |
| `0x100` through `0x107` | Initcall levels from pure to late |

See [ABI calls](HOSTED-ABI-MATRIX.md), [ownership](HOSTED-STATE-MATRIX.md)
and the [switch contract](SYSTEM-STATE-CONTRACT.md) for constraints.
