#!/usr/bin/env python3
"""Check the hosted EL1 switch layout and optional patched guest ABI."""
import argparse
from pathlib import Path
import re
import sys


def source(path, keep_strings=False):
    """Ignore comments and diagnostics while preserving ABI string values."""
    text = path.read_text(encoding="utf-8").replace("\\\n", "")
    return re.sub(r'("(?:\\.|[^"\\])*")|/\*.*?\*/|//[^\n]*',
                  lambda m: m[1] if keep_strings and m[1] else " ", text, flags=re.S)


def check_layout(gtest, switch):
    # The shared layout consists exclusively of naturally aligned 64-bit words.
    # Reject unfamiliar declarations instead of silently skipping their bytes.
    body = re.search(r"\bstruct\s+sdata\s*\{([^{}]*)\}\s*;", gtest)
    if not body:
        sys.exit("missing or unsupported struct sdata")
    fields = {}
    decls = body[1].strip().split(";")
    if decls.pop():
        sys.exit("unterminated sdata declaration")
    for decl in decls:
        field = re.fullmatch(r"\s*uint64_t\s+(\w+)\s*", decl)
        if not field or field[1].upper() in fields:
            sys.exit(f"unsupported or duplicate sdata field {decl.strip()!r}")
        fields[field[1].upper()] = len(fields) * 8

    offsets = {}
    for name, value in re.findall(r"^\s*\.equ\s+(\w+)\s*,\s*(.+)$", switch, re.M):
        if name == "HOST_FRAME_SIZE":  # host stack allocation, outside sdata
            continue
        if name in offsets:
            sys.exit(f"duplicate switch.S offset {name}")
        offsets[name] = int(value, 0)
    for name in sorted(fields.keys() | offsets.keys()):
        if fields.get(name) != offsets.get(name):
            sys.exit(f"{name} offset mismatch, sdata={fields.get(name)}, "
                     f"switch.S={offsets.get(name)}")
    size = len(fields) * 8
    reserve = re.search(r"^\s*switch_sdata:\s*\.space\s+(\w+)\s+switch_blob_end:",
                        switch, re.M)
    if not size or not reserve or int(reserve[1], 0) != size:
        sys.exit(f"switch_sdata must reserve exactly {size} bytes")
    print(f"sdata matches switch.S ({len(fields)} fields, {size} bytes)")


def check_switch(gtest, switch):
    reads = set(re.findall(r"^\s*mrs\s+\w+\s*,\s*(\w+)", switch.lower(), re.M))
    writes = set(re.findall(r"^\s*msr\s+(\w+)\s*,", switch.lower(), re.M))
    required = {"ttbr1_el1", "vbar_el1", "tpidr_el0", "tpidrro_el0",
                "tpidr_el1", "sp_el0", "daif", "ttbr0_el1", "cpacr_el1",
                "elr_el1", "spsr_el1", "far_el1", "esr_el1", "mdscr_el1",
                "tcr_el1", "sctlr_el1", "mair_el1"}
    for op, actual in (("mrs", reads), ("msr", writes)):
        if required - actual:
            sys.exit(f"missing {op} for {sorted(required - actual)}")

    # The probe flag must branch past the guest SP store, even if register
    # allocation or the number of the local forward label changes.
    guard = (r"\bldr\s+(x\d+)\s*,\s*\[(x\d+)\s*,\s*#IN_PROBE\]\s+"
             r"cbnz\s+\1\s*,\s*(\d+)f\s+mov\s+(x\d+)\s*,\s*sp\s+"
             r"str\s+\4\s*,\s*\[\2\s*,\s*#GUEST_SP\]\s+\3:")
    if not re.search(guard, switch):
        sys.exit("missing probe guard around guest SP store")
    bind = re.search(r"\bfn_kthread_bind\s*\(\s*task\s*,", gtest)
    wake = re.search(r"\bfn_wake_up_process\s*\(\s*task\s*\)", gtest)
    if not bind or not wake or bind.start() > wake.start():
        sys.exit("expected kthread_bind before the guest thread's first wake")
    if not re.search(r"->exit_reason\s*=\s*GUEST_EXIT_FAILED\s*;", gtest):
        sys.exit("missing guest failure exit assignment")


def abi_macros(path):
    macros = {}
    for name, body in re.findall(r"^\s*#\s*define\s+(HOSTED_\w+)\b(.*)$",
                                 source(path, keep_strings=True), re.M):
        if name in macros:
            sys.exit(f"duplicate {name} in {path}")
        macros[name] = body.strip()
    return macros


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="hosted-linux-guest source tree")
    parser.add_argument("linux", type=Path, nargs="?", help="patched Linux source tree")
    args = parser.parse_args()
    for name in ("SYSTEM-STATE-CONTRACT", "HOSTED-STATE-MATRIX", "HOSTED-ABI-MATRIX"):
        if not (args.root / "docs" / f"{name}.md").is_file():
            sys.exit(f"missing docs/{name}.md")

    loader = args.root / "loader/kpm-hosted"
    gtest = source(loader / "gtest.c")
    switch = source(loader / "switch.S")
    check_layout(gtest, switch)
    check_switch(gtest, switch)

    abi = abi_macros(args.root / "abi/hosted-abi.h")
    for name, value in (("HOSTED_CALL_FAIL", "25"), ("HOSTED_CALL_LAST", "28")):
        if abi.get(name) != value:
            sys.exit(f"ABI must define {name}={value}")
    if args.linux:
        guest = abi_macros(args.linux / "include/linux/hosted-abi.h")
        differences = [f"{key} loader={abi.get(key)!r} guest={guest.get(key)!r}"
                       for key in sorted(abi.keys() | guest.keys())
                       if abi.get(key) != guest.get(key)]
        if differences:
            sys.exit("ABI mismatch\n" + "\n".join(differences))
        print(f"Loader and guest agree on {len(abi)} HOSTED_ macros")
    print("P0 static state checks passed")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        sys.exit(str(error))
