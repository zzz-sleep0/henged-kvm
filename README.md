# hosted-linux-guest

Cloud build of the guest Linux kernel for the EL1 hosted-kernel experiment.

- `patches/0001-hosted-entry.patch` — enter with the MMU already on at
  `KIMAGE_VADDR`; `x0` = FDT virtual address, `x1` = boot status with bit 63
  set.
- `config/guest_defconfig` — 39-bit VA, 4K pages, minimal driver set.

The workflow builds `arch/arm64/boot/Image` with clang/LLD on Ubuntu and
uploads `Image`, `System.map` and `.config` as the `guest-kernel` artifact.

Only the kernel build lives here for now; everything else stays local until
it has been verified on the device.
