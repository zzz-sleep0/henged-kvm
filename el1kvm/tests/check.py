#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Check the reference model and build both modules without touching host devices."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parents[1]
DDK = ROOT.parent / "ddk/opt/ddk/kdir/android14-6.1"
KDIR = Path(os.environ.get("KDIR", DDK)).resolve()
CLANG = os.environ.get("CLANG", "clang")
BACKEND = ["uapi.c", "run.c", "traps.c", "reference.c", "integer.c", "simd.c", "transfer.c", "memory.c", "dirty.c", "events.c", "timer.c", "stats.c", "exceptions.c"]
TEST_FILES = ["tests/check.c", *BACKEND, "tests/guest.S"]


def run(args, *, env=None, capture=False):
    return subprocess.run(args, cwd=ROOT, env=env, text=True, check=True,
                          stdout=subprocess.PIPE if capture else None).stdout


def abi_bytes(obj):
    data = obj.with_suffix(".bin")
    run(["llvm-objcopy", "--dump-section", f".sh_abi={data}", obj])
    return data.read_bytes()


def check_abi(reference, obj, description):
    actual = abi_bytes(obj)
    if not reference or actual != reference:
        for i in range(0, max(len(reference), len(actual)), 8):
            a, b = reference[i:i + 8], actual[i:i + 8]
            if a != b:
                raise SystemExit(f"ABI mismatch with {description} at index {i // 8}: "
                                 f"{a.hex()} vs {b.hex()}")
        raise SystemExit("empty ABI table")
    print(f"PASS {len(reference) // 8} ABI entries, native vs {description}", flush=True)


def check_programs(work):
    """Check assembled test data against the original experiments word for word."""
    obj = work / "guest.o"
    run([CLANG, "-c", "tests/guest.S", "-o", obj])

    def compare(section, words, source, count=12):
        data = work / f"{section}.bin"
        run(["llvm-objcopy", "--dump-section", f".rodata.sh_{section}={data}", obj])
        if len(words) != count or data.read_bytes() != struct.pack(f"<{count}I", *words):
            raise SystemExit(f"instruction bytes differ from {source}")
        print(f"PASS {count} assembled {section} words match {source}", flush=True)

    for source, main, handler, nmain, nhandler in [
        (ROOT / "legacy/main.c", "mmio", "handler", 12, 16),
        (ROOT.parent / "experiments/el1mmio/main.c", "mmio", "handler", 12, 16),
        (ROOT.parent / "experiments/el1fault/main.c", "fault_main", "handler", 7, 16),
        (ROOT.parent / "experiments/el1guest/main.c", "guest_main", "guest_handler", 10, 15),
        (ROOT.parent / "experiments/el1exc/main.c", "exc_main", "exc_handler", 6, 8),
    ]:
        if not source.is_file():
            print(f"SKIP absent original program {source}", flush=True)
            continue
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", source.read_text(), flags=re.S)
        names = ("main_code", "handler") if main == "exc_main" else ("guest_main", "guest_handler")
        for name, section, count in zip(names, (main, handler), (nmain, nhandler)):
            array = text.split(name + "[] = {", 1)[1].split("};", 1)[0]
            compare(section, [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", array)], source, count)
    proto = ROOT.parent / "experiments/sparse-henge/proto.c"
    if not proto.is_file():
        print(f"SKIP absent original program {proto}", flush=True)
        return
    initial = proto.read_text().split("__builtin___clear_cache((char *)gp", 1)[0]
    words = dict()
    for off, text in re.findall(r"put\(gp,\s*(\d+),\s*(.*?)\);", initial):
        # proto.c uses a 4 KiB-aligned arena followed by the adjacent data page.
        if text == "enc_adrp((uintptr_t)gp + 24, (uintptr_t)ext_data, 2)":
            word = 0x90000000 | (1 << 29) | 2
        elif text == "0x91000042u | (unsigned)(((uintptr_t)ext_data & 0xfff) << 10)":
            word = 0x91000042
        else:
            word = int(text.rstrip("u"), 16)
        words[int(off)] = word
    compare("proto", [words[i] for i in range(0, 48, 4)], proto)


def offline(work, sanitize):
    check_programs(work)
    native = work / "native.o"
    run([CLANG, "-c", "tests/abi.c", "-o", native])
    reference = abi_bytes(native)
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-g"]
    env = os.environ.copy()
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                  "-fno-omit-frame-pointer"]
        libs = run([CLANG, "-print-resource-dir"], capture=True).strip() + "/lib/linux"
        env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, [libs, env.get("LD_LIBRARY_PATH")]))
    ddk = KDIR / "usr/include"
    variants = [("native", 4096, ["-O1"])]
    if (ddk / "asm/kvm.h").is_file():
        inc = ["-isystem", ddk]
        obj = work / "exported.o"
        run([CLANG, *inc, "-c", "tests/abi.c", "-o", obj])
        check_abi(reference, obj, "DDK usr/include")
        variants.extend(("ddk", size, ["-O2", *inc]) for size in (4096, 16384, 65536))
    else:
        print(f"SKIP missing DDK exported headers at {ddk}", flush=True)
    for name, size, extra in variants:
        print(f"Testing {name}, simulated page size {size}, sanitizers={sanitize}", flush=True)
        exe = work / f"offline-{name}-{size}"
        run([CLANG, *flags, *extra, f"-DPAGE_SIZE={size}UL", *TEST_FILES, "-o", exe])
        run([exe], env=env)
    return reference


def module_sources(backend):
    sources = ["Makefile", "main.c", "uapi.h", "execute.h", *BACKEND]
    if backend == "el1":
        sources = [f for f in sources if f not in ("reference.c", "integer.c", "simd.c")]
        sources.extend(["el1.c", "el1.h", "shadow.c", "entry.S", "gki.c", "gki.h"])
        sources.extend(p.relative_to(ROOT) for p in (ROOT / "kr").glob("*")
                       if p.suffix in {".h", ".c", ".S"})
    return sources


def check_gki_calls(ko, wrappers):
    """Verify the five typed call boundaries in the final Android object."""
    command = (ko.parent / ".gki.o.cmd").read_text().splitlines()[0].split()
    config = (KDIR / "include/config/auto.conf").read_text().splitlines()
    if "CONFIG_CFI_CLANG=y" not in config:
        return
    if "-fsanitize=kcfi" not in command or "-fno-sanitize=kcfi" in command:
        raise RuntimeError("expected the DDK KCFI flags for gki.o")
    asm = run(["llvm-objdump", "-d", "--no-show-raw-insn",
               "--disassemble-symbols=" + ",".join(sorted(wrappers)), ko], capture=True)
    for name in sorted(wrappers):
        body = asm.partition(f"<{name}>:")[2].split("\n\n", 1)[0]
        calls = re.findall(r"\b(?:blr|br)\s+x[0-9]+\b", body)
        if len(calls) != 1 or re.search(r"\bbrk\b", body):
            raise RuntimeError(f"check the noinline __nocfi boundary for {name} in {ko}")
    print(f"PASS Android KCFI build, {len(wrappers)} GKI call sites in {ko.name}", flush=True)


def check_gate(obj):
    """All 16 hardware vector slots must survive edits to the code between them."""
    symbols = {row[2]: int(row[0], 16) for line in run(["llvm-nm", "--defined-only", obj],
                                                       capture=True).splitlines()
               if len(row := line.split()) == 3}
    start, end = symbols["sh_el1_gate"], symbols["sh_el1_gate_end"]
    if start % 4096 or end - start != 4096:
        raise RuntimeError("gate must occupy one aligned page")
    with tempfile.TemporaryDirectory() as tmp:
        raw = Path(tmp) / "entry.bin"
        run(["llvm-objcopy", "-O", "binary", "-j", ".text", obj, raw])
        code = raw.read_bytes()[start:end]
    for slot in range(16):
        save, branch = struct.unpack_from("<II", code, slot * 128)
        if save != 0xd51bd040 or branch >> 26 != 5:  # MSR TPIDR_EL0, X0 and B
            raise RuntimeError(f"misplaced hardware vector {slot}")
    if ".rela.text" in run(["llvm-readelf", "-r", obj], capture=True):
        raise RuntimeError("unexpected text relocation in EL1 assembly")
    print("PASS aligned 4 KiB gate, 16 hardware vector slots and no text relocations", flush=True)


def check_symbols(ko, backend):
    names = {line.split()[-1] for line in run(["llvm-nm", ko], capture=True).splitlines() if line}
    native = {"sh_el1_enter", "sh_el1_gate", "sh_shadow_fault"}
    model = {"sh_integer", "sh_simd", "sh_step", "sh_exclusive"}
    history = {"sh_call_asm3", "sh_enter_guest", "sh_vectors"}
    if backend == "legacy":
        valid = "sh_call_asm3" in names and names.isdisjoint(native | model)
    elif backend == "el1":
        check_gate(ko.parent / "entry.o")
        valid = native <= names and names.isdisjoint(history | model)
        if "sh_gki_init" in names:
            functions = {"migrate_disable", "migrate_enable", "mmu_interval_notifier_insert",
                         "mmu_interval_notifier_remove", "mmu_interval_read_begin"}
            valid &= "kallsyms_name_to_addr" in names and names.isdisjoint(functions)
            wrappers = {f"sh_{name}" for name in functions}
            valid &= wrappers <= names
            if valid:
                check_gki_calls(ko, wrappers)
    else:
        valid = {"sh_integer", "sh_simd"} <= names and names.isdisjoint(history | native)
    if not valid:
        raise RuntimeError(f"wrong objects linked into {backend} module {ko}")


def kernel(work, reference, backend):
    legacy = backend == "legacy"
    module = work / (backend + "-build")
    module.mkdir()
    sources = module_sources(backend)
    if legacy:
        sources.extend(["legacy/main.c", "vec.S"])
        sources.extend(p.relative_to(ROOT) for p in (ROOT / "kr").rglob("*")
                       if p.suffix in {".h", ".c", ".S"})
    for src in sources:
        (module / src).parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(ROOT / src, module / src)
    shutil.copyfile(ROOT / "tests/abi.c", module / "abi.c")
    args = ["make", "-C", KDIR, "-j2", f"M={module}", "ARCH=arm64", "LLVM=1",
            "CONFIG_DEBUG_INFO_BTF_MODULES=", f"EL1KVM_LEGACY={int(legacy)}"]
    if backend == "reference":
        args.append("EL1KVM_BACKEND=reference")
    # Deliberately test the Kbuild default for EL1.
    run([*args, "modules"])
    ko = module / "el1kvm.ko"
    info = run(["llvm-readelf", "-p", ".modinfo", ko], capture=True)
    release = (KDIR / "include/generated/utsrelease.h").read_text().split('"')[1]
    if f"vermagic={release} " not in info:
        raise SystemExit(f"unexpected vermagic in {ko}")
    check_symbols(ko, backend)
    if not legacy:
        run([*args, "abi.o"])
        check_abi(reference, module / "abi.o", f"Kbuild {backend}")
    print(f"PASS {module.name}, {ko.stat().st_size} bytes, vermagic {release}, BTF disabled",
          flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true", help="enable Clang ASan and UBSan")
    parser.add_argument("--kernel", action="store_true", help="check isolated DDK build and ABI")
    parser.add_argument("--legacy", action="store_true", help="also compile original EL1 experiment")
    parser.add_argument("--qemu", action="store_true", help="paused QEMU initialization, no RUN")
    parser.add_argument("--qemu-run", action="store_true",
                        help="also compare bundled test images under the C interpreter and QEMU TCG")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="el1kvm-check-") as temp:
        work = Path(temp).resolve()
        os.environ["TMPDIR"] = str(work)
        reference = offline(work, args.sanitize)
        if args.qemu or args.qemu_run:
            sys.dont_write_bytecode = True
            from check_qemu import qemu_suite
            qemu_suite(work, CLANG, run, args.qemu_run)
        if args.kernel or args.legacy:
            kernel(work, reference, "el1")
            kernel(work, reference, "reference")
        if args.legacy:
            kernel(work, reference, "legacy")
        print("PASS ABI SHA-256", hashlib.sha256(reference).hexdigest())


if __name__ == "__main__":
    main()
