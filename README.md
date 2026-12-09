# hosted-linux-guest

Cloud build of the guest Linux kernel for the EL1 hosted-kernel experiment.

- `patches/0001-hosted-entry.patch` adds the hosted entry point.
- `patches/0002-hosted-safe-pagetables.patch` separates target mapping offsets
  from current page-table access offsets and activates new roots through the
  shared loader trampoline.
- `patches/0003-hosted-yield.patch` remembers the hostcall entry and hands the
  CPU back from the idle loop (`HOSTED_CALL_IDLE`) so the host can schedule.
- `config/guest_defconfig` is finalized by the workflow and checked by
  `scripts/check-hosted-config.py`: 39-bit VA, 4K pages, no relocation,
  PAC, BTI, SCS or LTO.

Entry ABI: `x0` = FDT physical address; `x1` = boot status with bit 63 set;
`x2` = page-aligned hostcall VA; `x3` = hostcall physical base;
`x4` = image `_text` physical address; `x5` = diagnostic stage.
The loader must map the FDT at `0xffffffc100000000` and the image at
`KIMAGE_VADDR`. Hostcall ID 3 requests a new root PA in `x1` and must return
`0x47545442` after switching through the host's tables. An older loader
is incompatible and will stop at a diagnostic exception.

The workflow builds `arch/arm64/boot/Image` with clang/LLD on Ubuntu and
uploads `Image`, `System.map`, `diag/kernel.config`, diagnostic sources and
objects, and a build manifest with commits and SHA256 hashes.

Use the matching repaired `kpm-gtest` loader. This remains an experimental
EL1 hosted kernel; a successful build does not establish device boot success.
The fixes were developed with AI assistance and checked with local target
object compilation and a userspace page-table reproducer. No device execution
is part of the build workflow.
