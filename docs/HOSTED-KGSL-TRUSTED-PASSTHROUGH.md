# Trusted KGSL passthrough

Hosted GPU access is a cooperative extension of the Android kernel. The Guest
kernel is built with the platform and is trusted to use the GPU session that the
KO assigns to its VM. The fast path therefore keeps KGSL's userspace ABI in the
Guest while moving request transport to shared memory.

## Data path

```text
Guest /dev/kgsl-3d0
        |
Guest KGSL backend and request ring
        |
KO shared-memory bridge
        |
VMM GPU worker and persistent host KGSL session
        |
Android /dev/kgsl-3d0
```

The existing synchronous `HOSTED_CALL_GPU` path remains the compatibility
backend. A negotiated ring backend handles normal allocation, submission and
completion traffic. The VMM remains responsible for session creation, reset,
timeouts and teardown.

## Lifetime rules

Each Guest has one long-lived host KGSL session. Guest contexts and buffer
objects receive stable host handles during registration. Submissions refer to
those handles and offsets, so the hot path does not rebuild page lists or
reopen the host device. Completion records contain a sequence number and the
host timestamp or sync status.

The trusted mode validates Guest RAM and buffer bounds when an object is
registered. Normal submissions validate only ring indices, object handles,
offsets and lengths. Reset invalidates the generation and all handles.

## Rollout

1. Define a versioned request and completion ring ABI.
2. Add feature negotiation while retaining synchronous fallback.
3. Add Guest-side batching for submit, timestamp and wait.
4. Add KO mapping and doorbell handling.
5. Move VMM GPU work to a persistent worker with cached contexts and BOs.
6. Measure per-frame exits, ring batches, host ioctls and GPU busy time.

The ring is a transport optimization. It does not change KGSL object ownership,
DMA-BUF identity checks or reset semantics.
