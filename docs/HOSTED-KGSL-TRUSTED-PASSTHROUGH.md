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

A missing offer or failed ring setup fails the Guest open because regular
KGSL operations have no compatibility transport. Once a group is published
the Guest never retries it through the control channel. A corrupt queue or
unknown GPU retirement fails the session. A lost worker response times out
in the KO and stops the VM.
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

## Confirmed retirement and sync files

Patch 0058 uses 256 bytes of existing ring v4 page padding for 32 atomic
context/timestamp pairs. The host clears a slot on context creation, successful
submission and destruction. Only a confirmed retirement of the latest
submission publishes a pair. The Guest checks the session generation and
requires both fields to match the latest local submission. A collision or
an older VMM with zeroed padding falls back to the existing ring request.

Patch 0059 exports an unsignaled dma_fence for a known pending latest
timestamp. A worker pins the file, issues short KGSL waits and drops the
client lock between attempts. It reports errors through the fence and uses
a 1500 ms deadline. Successful context destruction drains before reuse.
Duplicate exports share the pending fence. Older timestamps and occupied
slots retain the synchronous path. This keeps one outstanding request group
per session. It does not replace Android release fences.

Patch 0065 remembers past completions across subsequent submissions. Each
open file has 32 context slots. Two 64-bit masks per slot track the submitted
and confirmed timestamps within 63 ticks of the latest submission. A successful
wait, a retired timestamp query or an exact shared retirement record can
confirm a submitted timestamp. The Guest samples the shared word before
publishing another submit, including a batch. A missed update costs a request.

A WAIT can return locally only for an exact match in both masks after the
ring checks pass. A retired timestamp query can return only the confirmed
latest stamp. Skipped timestamps and older stamps outside the window go
to the worker. A timeout leaves the wait unconfirmed. Context changes,
timestamp reuse and wrap discard the old window. A nonzero reset status or
a failed ring operation other than a wait timeout clears all windows on
the file. The ring layout and the host retirement barriers are unchanged.

Run `make -C tests/gpu check-wait-reuse` on a Linux development host to
test the patched Guest ring path with a mock worker. No GPU is required.

For scanout the VMM sends all relevant worker barriers before waiting for
replies. A failed barrier still requires consuming the other outstanding
replies before processing another control operation.

## Measurement

Use the same machine package, disk, CPU count, RAM and drivers for each
foreground run. Set these variables on the VMM process before launch.

| Configuration | Transport | When the VMM waits for retirement |
| --- | --- | --- |
| Default | Shared ring | On demand and before lifetime transitions |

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
