# hosted-linux-guest

The project runs a trusted arm64 Linux guest from a standard Android/GKI
kernel module. The active implementation is
[`hosted_guest.ko`](loader/ko-hosted/): the module checks the host, verifies
a matched guest build, and implements guest entry, context switching,
hostcall dispatch, guest memory and boot. The legacy KPM under
`loader/kpm-hosted` is retired historical code and is not part of the
current build or runtime path (see [KPM-RUNTIME.md](docs/KPM-RUNTIME.md)).
The host and guest share EL1, so a guest fault or stalled guest can corrupt
or hang the host.

The current Guest kernel direction and patch sequence are in
[GUEST-PATCH-ARCHITECTURE.md](docs/GUEST-PATCH-ARCHITECTURE.md). The more
detailed address-space and KO runtime design is in
[KO-RUNTIME-ARCHITECTURE.md](docs/KO-RUNTIME-ARCHITECTURE.md). The KVM/arm64
trap and ownership coverage checklist is in
[KVM-HOSTED-COVERAGE.md](docs/KVM-HOSTED-COVERAGE.md).

## Native arm64 build

The manual [build workflow](.github/workflows/build.yml) uses an arm64
runner, LLVM 18 and Linux v7.4-rc5.
It applies the numbered patches in order, checks the shared ABI and builds
the guest kernel. The `guest-arm64-4k` artifact contains the verified Image,
System.map and resolved `.config`. Failure diagnostics are uploaded as
`guest-kernel-diagnostics`. The host module is built locally against a DDK
tree as described in [docs/LOCAL-KO-BUILD.md](docs/LOCAL-KO-BUILD.md); no
build step loads a module.

To build locally, use native arm64 Clang/LLD and LLVM tools, Python 3.11+
with the standard library, make, dtc, libfdt.so.1, fdtget, fdtput, sha256sum and pahole.
Use the workflow's guest configuration steps with a clean kernel checkout.
Set `GUEST_DIR` to the patched, built tree containing `.config`,
`include/linux/hosted-abi.h`, `arch/arm64/boot/Image` and `System.map`.
`KDIR` should point to the target host's kernel build with its generated
headers, `.config`, `Module.symvers`, native build tools and matching
`vmlinux` for BTF. Use a fresh output directory for each bundle.

```sh
test "$(uname -m)" = aarch64
GUEST_DIR=/path/to/built/guest
KDIR=/path/to/host/build
GKI_DIRS=/path/to/android/common/android
python3 tools/check-system-state.py . "$GUEST_DIR"
make -C loader/ko-hosted KDIR="$KDIR" GUEST_DIR="$GUEST_DIR" \
  GKI_DIRS="$GKI_DIRS" LLVM=-18 W=1 BUNDLE_DIR="$PWD/bundle" bundle
(cd bundle && sha256sum -c SHA256SUMS)
```

The state checker compares guest ABI macros and checks the KO switch/runtime
layout. The KO build checks the ABI header byte for byte, the guest config,
the linked image layout and the shared [DTB template](config/guest.dts).
It checks the module's AArch64 ELF metadata, vermagic, versioned imports
and BTF when configured. `GKI_DIRS` accepts space-separated directories
containing `abi_gki_aarch64.stg`. Each supplied snapshot must agree with
the imported symbol CRCs. The `check` target runs the offline tests without
publishing a bundle. These checks cannot establish vendor kernel compatibility,
signature acceptance, or a successful boot.

## Bundle and controls

The module requests the three firmware paths below through
`request_firmware_direct`. They are relative to the host firmware search
path. Keep the files with their paired KO. The build checks their names,
sizes and SHA-256 digests against the final module's `.hosted_files` section
before publishing. The module checks size and digest again at runtime.

```text
bundle/
  hosted_guest.ko
  SHA256SUMS
  hosted-linux-guest/
    Image
    System.map
    guest.dtb
```

The KO exposes `control` (write) and `status` (read) under
`/sys/devices/hosted_guest/`. Both are restricted to the owner. Write a
single command with an optional trailing newline. An accepted asynchronous
command enters `queued`. Wait for `state=done` and check `rc` for the result.

| Command | Effect |
|---|---|
| `check` | Check CPU0, EL1, 39-bit VA, 4 KiB pages and host register settings. |
| `verify` | Check the host and all three files, releasing each after validation. |
| `stage` | Check the same inputs and hold all three read-only firmware references on success. |
| `populate` | Allocate zeroed 4 KiB pages, copy the staged files and fill the private DTB. |
| `release` | Release all held pages and staged references synchronously. |
| `stop` or `linux stop` | Request cancellation of queued or running work. |
| `reset` | With `linux boot` running, reset the virtual-hardware ledger, force an exit at the next hostcall or host IRQ handoff, reload the staged guest into fresh RAM, and re-enter within the same operation. |
| `deny <memory\|time\|timer\|console\|irq>` | With `linux boot` running, mark one virtual facility unavailable without terminating the guest; matching hostcalls and the guest VHW query return EPERM. |
| `revoke <memory\|time\|timer\|console\|irq>` | With `linux boot` running, revoke one virtual facility and force an exit at the next hostcall or host IRQ handoff. |
| `dry` / `run` | Build and optionally enter the generated HELLO/EXIT probe. |
| `linux dry` / `linux run` | Build an entry-page guest mapping and run the bounded Linux probe. |
| `linux boot dry` | Fill the guest map area, validate the full image/FDT mappings and build tables without entering the guest. |
| `linux boot` | Enter the full Linux guest using the loader-built initial tables. |
| `irq run` | Enter a generated spin probe with physical IRQs unmasked; the first host IRQ is taken through the loader-owned vector and exits the guest. |

`verified` counts files checked by the current or last operation. `staged=1`
means the complete set is held. A failed or canceled stage drops partial
references. A new `check` preserves staged files. Release them before another
`stage` or `verify`. On unload the KO rejects new requests, drains sysfs
callbacks and the private queue, then releases retained resources. The
native control tests model these transitions in one process. Real workqueue
concurrency and device loading still need validation.

`populate` allocates guest RAM; an explicit `reset` frees and repopulates the
same staged guest inside its running `linux boot` operation. The read-only
`ram_mib` module parameter defaults to 160 MiB and accepts 160 through 2048
MiB, including 128 MiB for bootstrap data. The loader uses order-0 pages.
Allocation or copy failure releases those pages and preserves the staged
firmware.
Status shows the allocated MiB, page count and software index size.
The 4K guest owns a loader-filled mode4 map area after the early stack, so
its page-table and physical-address conversions can resolve the scattered
host backing. `linux boot` additionally verifies every image page, the FDT
and the shared stub at each `SET_TTBR`.

The writable `checkpoint` module parameter stops a full boot cooperatively
at a guest TRACE id (1 through 15) or an initcall stage (`0x100` through
`0x107`); zero disables it. A checkpoint exit reports `rc=0`,
and the progress in dmesg.  A full Linux guest arms physical host IRQ
handoff at TRACE 1. Its IRQ entry then hands host IRQs to the loader, which
services the pending host interrupt and resumes the guest; the guest's
logical mask stays separate. `stop` is checked on every hostcall and every
host IRQ handoff, so a running guest has a forced-stop point between
hostcalls. Physical `VBAR` is now loader-owned: the loader's forwarding
vector saves `x16/x17` on the active guest stack and branches to 16 fixed
guest stubs; each stub restores that pair and enters the original guest
vector entry. The guest build skips its `__primary_switched` and
`__secondary_switched` VBAR writes under `CONFIG_HOSTED`. At every guest
hostcall the loader rejects a saved VBAR that is not its own.

`irq run` is a focused proof of forced preemption: the generated guest
spins without calling the loader, but a real host timer IRQ enters the
loader-owned vector, records the interrupted ELR, and completes with
`rc=0`.  The full guest boot with host IRQ handoff reached initcall stage
`0x107` with `calls=819`, `refused=0`.  The writable `guest_spin` parameter
returns `HOSTED_EVENT_SPIN` from TRACE 1 and puts the full guest in a
no-hostcall loop. With `checkpoint=0`, the device run logged `guest spin
requested at trace=1`, a serviced physical host IRQ, and `forced stop at
call=27`; the operation ended `rc=-125`. This validates that stop is
delivered from the host IRQ handoff without further guest hostcalls.
The loader-owned VBAR run also logged `guest VBAR remains loader-owned`;
`linux run` and `irq run` regressions passed.

The loader also owns a virtual-hardware presence ledger. Bits are
`memory=0x1`, `time=0x2`, `timer=0x4`, `console=0x8`, `irq=0x10`; status
reports `vhw_revoked` and `vhw_resets`. A new `populate` starts a guest with
every facility present. `reset` during a running full guest resets the
ledger, forces an exit, then reloads the same staged image into fresh guest
RAM and re-enters while the `linux boot` operation stays running.
`revoke <name>` marks one facility revoked and forces a terminal exit.
`deny <name>` marks the same availability bit without terminating the guest;
the guest can query it with `HOSTED_CALL_VHW`, and matching hostcalls return
`HOSTED_EPERM`.
With the spin guest, `revoke console` ended `rc=-1` with
`detail=revoked` and `vhw_revoked=0x8`. A `reset` logged
`forced reset at call=27`, the operation remained running, a second
`guest spin requested` and loader-owned VBAR appeared, and `vhw_resets`
increased; a following `stop` ended at `call=27`. Device backends beyond the
hostcall-backed facilities are not implemented yet.

The guest `guest_vhw=1` test mode checks the new ABI. With `deny time`, the
guest loop reported `guest trace=512` (raw TIME access denied) and ended
`rc=-2`, `detail=guest-failed`, `vhw_revoked=0x2`. With `deny console`, it
reported `guest trace=259` (VHW query denied) and `vhw_revoked=0x8`.

The [hostcall ABI](docs/HOSTED-ABI-MATRIX.md),
[ownership matrix](docs/HOSTED-STATE-MATRIX.md) and
[switch contract](docs/SYSTEM-STATE-CONTRACT.md) describe the current and
legacy execution models.
