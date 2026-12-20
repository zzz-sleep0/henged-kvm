# Local ARM64 KO builds

The guest Image remains a cloud-built input. The KO can be rebuilt on this
ARM64 host without rebuilding the GKI or guest kernel. The DDK supplies build-
time inputs, with no runtime library linked into the module. The external-module
build combines kernel headers with generated configuration files, the exact
exported-symbol CRC table, Kbuild scripts and linker tools. This GKI enables
module BTF, which also uses the matching vmlinux and BTF resolver.

## KMI release builds

The workflow builds modules independently of the Guest and VMM for `android14-6.1` and `android15-6.6` using
digest-pinned DDK images. The release configuration requires 4 KiB pages
and 39-bit virtual addresses. The backend uses the same exported
`on_each_cpu_mask` interface with the current worker removed from the peer
mask while preemption is disabled.

`scripts/build-ddk.sh` builds a temporary modpost with upstream export
validation and CRC generation enabled. The script copies the DDK config,
kernel release, symbol versions and arm64 GKI snapshot for independent
checks outside the container. `make check-prebuilt` rejects a wrong target,
missing or incorrect CRCs (including module_layout), absent BTF or mismatched
vermagic. Normal host
module loading and signature policy still apply.

For a configured local KDIR with matching `gki-abi/gki-*` inputs, set
`KMI=android14-6.1` or `KMI=android15-6.6` on the make command below.
Pass `VMM="$PWD/vmm/hosted"` with `KMI` and the `bundle` target to assemble
a private machine directory. Omit `VMM` to keep Image, System.map and the
DTB as separate files. Each output directory must be new. Do not mix
files from different builds.

## What the DDK contributes

The current local GKI source and output are ../ddk/src/android14-6.1 and
../ddk/native-ko-build. The output identifies itself as Linux 6.1.166. Its
external-module build consumes these inputs:

| Input | Purpose |
|---|---|
| Kernel source include/, arch/arm64/include/, scripts/, Makefile and arch/arm64/Makefile | Linux and arm64 headers plus the Kbuild rules that consume them |
| Output .config, include/config/ and include/generated/ | Resolved host configuration and generated headers used to compile the module |
| Output arch/arm64/include/generated/ | Generated arm64 assembly and UAPI headers |
| Output Module.symvers | CRCs for imported exports with CONFIG_MODVERSIONS=y |
| Output scripts/basic/fixdep, scripts/mod/modpost-checked and scripts/module.lds | Native Kbuild dependency scanning, checked module metadata and final linker layout |
| Output tools/bpf/resolve_btfids/resolve_btfids, matching vmlinux and pahole | Module BTF generation and type-ID resolution with CONFIG_DEBUG_INFO_BTF_MODULES=y |
| clang/clang-18, LLVM 18 tools and the host linker | Native arm64 module compilation and linking |
| GKI abi_gki_aarch64.stg snapshots | Separate offline KMI CRC checks by tools/check-ko.py. Kbuild itself does not read these files. |

The staging script places source headers and Kbuild support files under a
separate source/ directory. That directory holds include/,
arch/arm64/include/, scripts/ and the required makefiles. The matching generated
output is copied into the staged KDIR. The large vmlinux is linked by symlink
to avoid duplicating it. Kbuild writes into the staged output, leaving the
original DDK tree untouched. The staging script refuses to replace an existing
destination.

## Stage and build

From the repository root, create the staging tree. Defaults use the local
6.1.166 source and output, the linked matching vmlinux, and both the 6.1.166
and 6.1.157 GKI ABI snapshots.

~~~~sh
python3 scripts/stage-ko-kdir.py
~~~~

Run the component you changed. Only firmware packing needs a Guest build.

~~~~sh
export PATH=/path/to/clang/bin:$PATH
KDIR=/path/to/ddk/staged-ko-kdir-headers-6.1.166
make -C loader/ko-hosted KDIR="$KDIR" LLVM=-18 W=1 modules
make -C loader/ko-hosted KDIR="$KDIR" LLVM=-18 W=1 check
make -C loader/ko-hosted GUEST_DIR=/path/to/guest-arm64-4k prepare
~~~~

Copy the generated input into the machine directory. Its 36-byte trailer
contains three component sizes and six DTB offsets. Repack earlier raw
concatenations with the matching Image and System.map before using them.
Use trusted inputs. The KO no longer authenticates their contents.

Pushes changing only the VMM or KO run just that component. Manual
workflow targets include vmm, ko, android14-6.1, android15-6.6 and full.
A full run combines the independent outputs into both machine packages.

This is a local build against the available 6.1.166 DDK. The connected device
has been reported as 6.1.157, and GKI STG CRC agreement does not prove
vendor-specific compatibility, module-signature acceptance or successful
loading. It establishes a candidate for the later device preflight only.
Nothing in this procedure loads a module or rebuilds the guest kernel.
