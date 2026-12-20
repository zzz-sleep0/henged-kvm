# Trusted KGSL passthrough

Hosted runs a trusted Guest kernel with Android's KGSL driver. One Guest open
description owns one long-lived Android KGSL fd. A display-app session has its
own worker process because KGSL associates address spaces with processes.
The worker thread runs in that process and shares its context and BO tables.
No hook into the Android KGSL driver is required.

## Opening and closing a session

The Guest sends `HGPU_OPEN` on the existing control channel. A capable VMM
returns the [ring version and features](../abi/hosted-gpu-ring.h) and a
boot-generation/session pair. A Guest that recognizes the offer sends
`HGPU_RING_ATTACH` with a one-time list of Guest pages. The KO allows one
mapping for the exact length and pending transaction serial. It takes its
header from the first page that it maps. The KGSL process binds an eventfd
to that same transaction. Each of the 12 possible sessions has an independent
KO wait queue and eventfd.

An absent offer or failed setup leaves the original synchronous client
available. Once a group is published the Guest never retries it through
the control channel. A corrupt queue or unknown GPU retirement fails the
session. A lost worker response times out in the KO and stops the VM.
Close and reset wake and join the worker, wait for pending GPU work, then
drop the context and BO handles. The Guest keeps the ring pages until close
returns. Reset completes before Guest RAM is reused.

## Steady state

[Patch 0056](../patches/0056-hosted-gpu-ring.patch) uses the client mutex
to serialize groups. Both sides use release/acquire publication, wrapping
32-bit indices and a 64-bit sequence per request. A single logical submission
of up to 256 IBs occupies up to 11 slots. All fragments become visible at
once and the VMM issues one native submission for the assembled list.

* Property queries, context creation/destruction, BO release, cache flush,
  submit, timestamp and wait go directly to the session worker.
* A worker briefly polls after a group and sleeps on its eventfd when idle.
  If the Guest sees the completion during its own bounded poll it makes no
  hostcall. Otherwise `HGPU_RING_KICK` passes only generation and head in
  registers. The KO wakes the worker as needed and parks the calling vCPU.
  The worker sends a header-only wakeup if the KO has a waiter. Neither
  the main device loop nor the display RPC socket forwards these packets.
* Native allocation and local DMA-BUF registration still require a validated
  page list. The KO passes a single-use mmap serial directly to the session worker and publishes the allocation. The main loop checks Android buffer ownership on import and
  controls display, input, session setup and teardown.

The Guest waits for the result of the KGSL ioctl so it can return the real
timestamp or error to Mesa. With asynchronous retirement, the GPU can keep
executing earlier submissions while the application prepares the next one.
A successful wait for the latest timestamp retires the ordered prefix on that
context. Explicit waits, cross-context dependencies and sync-file exports
retain their completion semantics. BO release and external cache flush drain
pending contexts since the VMM cannot infer every resource from the IB list.
Before a display flip the VMM also drains clients that imported the target
slot. Android release fences still govern buffer reuse.

## Measurement

Use the same machine package, disk, CPU count, RAM and drivers for each
foreground run. Set these variables on the VMM process before launch.

| Configuration | Transport | When the VMM waits for retirement |
| --- | --- | --- |
| `HOSTED_KGSL_RING=0` | Original framed requests | After every submission |
| `HOSTED_KGSL_ASYNC=0` | Shared ring | After every submission |
| Default | Shared ring when negotiated | On demand and before lifetime transitions |

A `kgsl-ring:` line reports requests, published groups, Guest kicks, eventfd
wakeups, completion notices and allocations for each session. The difference between
`groups` and `kicks` counts groups completed entirely through shared memory.
Check `error=0` and compare `submits`, `retired` and `waits` in the final
`kgsl:` summary. A missing ring line means the run did not exercise the ring.

The [GPU smoke image](../tests/gpu/make-smoke.sh) accepts
`--append hosted.gpu_bench=1`. It adds five timed samples after warmup for
device-property queries and GLES bursts. Each burst flushes 128 frames,
waits for hardware completion once and checks the final pixel. Run
`tests/gpu/info --bench` and `HGPU_BENCH=1 tests/gpu/draw 64` using the
same Mesa build in the Android container for a direct comparison. These
small offscreen workloads do not measure compositor FPS.
