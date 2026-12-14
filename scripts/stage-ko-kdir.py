#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Stage a writable external-module KDIR from a local ARM64 GKI build."""
import argparse
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT.parent


def required_files(build, source, vmlinux):
    paths = [
        build / ".config",
        build / "Module.symvers",
        build / "include/config/auto.conf",
        build / "include/generated/autoconf.h",
        build / "include/generated/utsrelease.h",
        build / "arch/arm64/include/generated/asm",
        build / "scripts/basic/fixdep",
        build / "scripts/mod/modpost",
        build / "scripts/mod/modpost-checked",
        build / "scripts/module.lds",
        build / "tools/bpf/resolve_btfids/resolve_btfids",
        source / "Makefile",
        source / "include",
        source / "arch/arm64/include",
        source / "arch/arm64/Makefile",
        source / "scripts",
        vmlinux,
    ]
    missing = [path for path in paths if not path.exists()]
    if missing:
        details = (chr(10) + "  ").join(str(path) for path in missing)
        raise ValueError("incomplete GKI module build inputs:" + chr(10) + "  " + details)


def copy_kernel_build_sources(source, destination):
    """Copy headers and the small set of Kbuild support sources, not the full tree."""
    destination.mkdir(parents=True)
    for name in ("Makefile", "Kbuild"):
        path = source / name
        if path.is_file():
            shutil.copy2(path, destination / name)
    shutil.copytree(source / "include", destination / "include", symlinks=True)

    def omit_unneeded_dtc_links(directory, names):
        if Path(directory) == source / "scripts/dtc":
            return {"include-prefixes"}.intersection(names)
        return set()

    shutil.copytree(source / "scripts", destination / "scripts", symlinks=True,
                    ignore=omit_unneeded_dtc_links)

    arm64 = destination / "arch/arm64"
    arm64.mkdir(parents=True)
    for name in ("Makefile", "Kbuild", "Makefile.postlink"):
        path = source / "arch/arm64" / name
        if path.is_file():
            shutil.copy2(path, arm64 / name)
    shutil.copytree(source / "arch/arm64/include", arm64 / "include", symlinks=True)


def kernel_version(source):
    values = {}
    lines = (source / "Makefile").read_text(encoding="ascii").splitlines()
    for line in lines:
        match = re.match(r"^(VERSION|PATCHLEVEL|SUBLEVEL)\s*=\s*(\d+)", line)
        if match:
            values[match.group(1)] = match.group(2)
    if set(values) != {"VERSION", "PATCHLEVEL", "SUBLEVEL"}:
        raise ValueError(f"cannot read kernel version from {source / 'Makefile'}")
    return ".".join(values[name] for name in ("VERSION", "PATCHLEVEL", "SUBLEVEL"))


def stage(args):
    build = args.build.resolve(strict=True)
    source = args.source.resolve(strict=True)
    vmlinux = args.vmlinux.resolve(strict=True)
    output = args.output.absolute()
    required_files(build, source, vmlinux)

    release = (build / "include/config/kernel.release").read_text(encoding="ascii").strip()
    expected = kernel_version(source)
    if not release or release.split("-", 1)[0] != expected:
        raise ValueError(f"build release {release!r} does not match source version {expected}")
    config = (build / ".config").read_text(encoding="ascii")
    if "CONFIG_ARM64=y" not in config:
        raise ValueError("KDIR is not configured for arm64")

    gki = [path.resolve(strict=True) for path in args.gki_stg]
    for path in gki:
        if not path.is_file() or path.name != "abi_gki_aarch64.stg":
            raise ValueError(f"expected an abi_gki_aarch64.stg file, got {path}")
    if output.exists():
        raise ValueError(f"refusing to replace existing output {output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(prefix=f".{output.name}.", dir=output.parent))
    try:
        def omit_source_links(directory, names):
            if Path(directory) == build:
                return {"source", "vmlinux"}.intersection(names)
            return set()

        shutil.copytree(build, temporary, dirs_exist_ok=True,
                        symlinks=True, ignore=omit_source_links)
        copy_kernel_build_sources(source, temporary / "source")
        (temporary / "vmlinux").symlink_to(vmlinux)
        newline = chr(10)
        makefile = f"# Staged external-module output tree.{newline}include {output / 'source' / 'Makefile'}{newline}"
        (temporary / "Makefile").write_text(makefile, encoding="ascii")
        abi_dir = temporary / "gki-abi"
        abi_dir.mkdir()
        for index, path in enumerate(gki, 1):
            target = abi_dir / f"gki-{index}"
            target.mkdir()
            shutil.copy2(path, target / path.name)
        if output.exists():
            raise ValueError(f"refusing to replace output created concurrently {output}")
        os.rename(temporary, output)
    except BaseException:
        shutil.rmtree(temporary, ignore_errors=True)
        raise

    print(f"KDIR={output}")
    print(f"kernel_release={release}")
    print(f"vmlinux={vmlinux} ({vmlinux.stat().st_size} bytes, shared read-only)")
    print(f"KDIR generated files copied from {build}")
    print(f"kernel headers and Kbuild support copied from {source} to {output / 'source'}")
    print("full kernel source tree is not copied")
    print(f"GKI ABI snapshots copied={len(gki)}")
    print("Build the KO with PATH=/root/hosted-work/clang:$PATH and LLVM=-18.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=WORK / "ddk/native-ko-build",
                        help="configured ARM64 kernel output tree")
    parser.add_argument("--source", type=Path, default=WORK / "ddk/src/android14-6.1",
                        help="matching kernel source tree")
    parser.add_argument("--vmlinux", type=Path,
                        default=WORK / "ddk/kdir/android14-6.1/vmlinux",
                        help="matching linked vmlinux used for module BTF")
    parser.add_argument("--gki-stg", type=Path, action="append", default=None,
                        help="GKI ABI snapshot to copy for offline CRC checking, repeatable")
    parser.add_argument("--output", type=Path,
                        default=WORK / "ddk/staged-ko-kdir-headers-6.1.166",
                        help="new output directory, which must not already exist")
    args = parser.parse_args()
    if args.gki_stg is None:
        args.gki_stg = [
            WORK / "ddk/native-ko-build/source/android/abi_gki_aarch64.stg",
            WORK / "ko-work/android14-6.1.157_r00/abi_gki_aarch64.stg",
        ]
    try:
        stage(args)
    except (OSError, ValueError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
