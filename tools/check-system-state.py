#!/usr/bin/env python3
"""Check the current KO switch/runtime layout and optional patched guest ABI."""
import argparse
from pathlib import Path
import re
import sys


def source(path, keep_strings=False):
    """Ignore comments and diagnostics while preserving ABI string values."""
    text = path.read_text(encoding="utf-8").replace("\\\n", "")
    return re.sub(r'("(?:\\.|[^"\\])*")|/\*.*?\*/|//[^\n]*',
                  lambda m: m[1] if keep_strings and m[1] else " ", text, flags=re.S)


def check_layout(runtime, switch):
    # The shared layout consists exclusively of naturally aligned 64-bit words.
    # Reject unfamiliar declarations instead of silently skipping their bytes.
    body = re.search(r"\bstruct\s+sdata\s*\{([^{}]*)\}\s*;", runtime)
    if not body:
        sys.exit("missing or unsupported struct sdata")
    fields = {}
    decls = body[1].strip().split(";")
    if decls.pop():
        sys.exit("unterminated sdata declaration")
    for decl in decls:
        field = re.fullmatch(r"\s*(?:uint64_t|u64)\s+(\w+)\s*", decl)
        if not field or field[1].upper() in fields:
            sys.exit(f"unsupported or duplicate sdata field {decl.strip()!r}")
        fields[field[1].upper()] = len(fields) * 8

    # Six saved register pairs precede the per-entry vCPU pointer.
    for name, expected in (("HOST_VCPU", 96), ("HOST_FRAME_SIZE", 112)):
        if not re.search(rf"^\s*\.equ\s+{name},\s*{expected}$", switch, re.M):
            sys.exit(f"unexpected host stack frame offset: {name}")
    offsets = {}
    for name, value in re.findall(r"^\s*\.equ\s+(\w+)\s*,\s*(.+)$", switch, re.M):
        if name in {"HOST_FRAME_SIZE", "HOST_VCPU", "HOSTED_CALL_HOST_IRQ"}:  # not sdata fields
            continue
        if name in offsets:
            sys.exit(f"duplicate switch.S offset {name}")
        offsets[name] = int(value, 0)
    for name in sorted(fields.keys() | offsets.keys()):
        if fields.get(name) != offsets.get(name):
            sys.exit(f"{name} offset mismatch, sdata={fields.get(name)}, "
                     f"switch.S={offsets.get(name)}")
    size = len(fields) * 8
    slot = re.search(r"^\s*switch_sdata_ptr:\s*\.quad\s+0\s+switch_blob_end:",
                     switch, re.M)
    if not size or not slot:
        sys.exit("switch_blob must end with the switch_sdata_ptr literal")
    for required in ("FPSIMD_SAVE_PTR", "FPSIMD_SAVED",
                     "HOST_FPSIMD_SAVE_PTR", "HOST_FPSIMD_SAVED",
                     "HOST_PAN", "GUEST_PAN", "HOST_CNTKCTL_EL1",
                     "GUEST_CNTKCTL_EL1", "HOST_DIT", "GUEST_DIT",
                     "HOST_SSBS", "GUEST_SSBS"):
        if required not in fields:
            sys.exit(f"missing required switch state {required}")

    constants = {name: int(re.sub(r"[uUlL]+$", "", value), 0)
                 for name, value in re.findall(
                     r"^\s*#define\s+(PROBE_\w+)\s+(\w+)\s*$", runtime, re.M)}
    required_constants = ("PROBE_PAGE_SIZE", "PROBE_FPSIMD_OFF",
                          "PROBE_HOST_FPSIMD_OFF", "PROBE_SDATA_OFF",
                          "PROBE_FPSIMD_SIZE")
    missing_constants = [name for name in required_constants
                         if name not in constants]
    if missing_constants:
        sys.exit(f"missing shared-page constants {missing_constants}")
    page = constants["PROBE_PAGE_SIZE"]
    guard = constants["PROBE_FPSIMD_SIZE"]
    intervals = {
        "host FPSIMD": (constants["PROBE_HOST_FPSIMD_OFF"],
                        constants["PROBE_HOST_FPSIMD_OFF"] + guard),
        "guest FPSIMD": (constants["PROBE_FPSIMD_OFF"],
                         constants["PROBE_FPSIMD_OFF"] + guard),
        "sdata": (constants["PROBE_SDATA_OFF"],
                  constants["PROBE_SDATA_OFF"] + size),
    }
    page1_start, page1_end = page, 2 * page
    for name, (start, end) in intervals.items():
        if start < page1_start or end > page1_end:
            sys.exit(f"{name} does not fit in shared page 1: {start:#x}..{end:#x}")
    ordered = sorted((start, end, name) for name, (start, end) in intervals.items())
    for (_, end, name), (start, _, next_name) in zip(ordered, ordered[1:]):
        if end > start:
            sys.exit(f"{name} overlaps {next_name} in shared page 1")
    print(f"sdata matches switch.S ({len(fields)} fields, {size} bytes)")


def check_switch(runtime, switch, main):
    # Guest Linux has no pointer-authentication context switch. A new
    # worker must not inherit the host task's authentication enables.
    entry = switch.split("switch_host_enter:", 1)[-1].split("ldr\tx5, [x9, #GUEST_ARG5]", 1)[0]
    for mask in ("3 << 30", "1 << 27", "1 << 13"):
        if f"bic\tx10, x10, #({mask})" not in entry:
            sys.exit("missing guest SCTLR pointer authentication initialization")
    reads = set(re.findall(r"^\s*mrs\s+\w+\s*,\s*(\w+)", switch.lower(), re.M))
    writes = set(re.findall(r"^\s*msr\s+(\w+)\s*,", switch.lower(), re.M))
    required = {"ttbr1_el1", "vbar_el1", "tpidr_el0", "tpidrro_el0",
                "tpidr_el1", "sp_el0", "daif", "ttbr0_el1", "cpacr_el1",
                "elr_el1", "spsr_el1", "far_el1", "esr_el1", "mdscr_el1",
                "tcr_el1", "sctlr_el1", "mair_el1",
                "s3_0_c4_c2_3", "cntkctl_el1",
                "csselr_el1", "contextidr_el1", "par_el1", "afsr0_el1",
                "afsr1_el1", "amair_el1",
                "s3_3_c4_c2_5", "s3_3_c4_c2_6"}
    for op, actual in (("mrs", reads), ("msr", writes)):
        if required - actual:
            sys.exit(f"missing {op} for {sorted(required - actual)}")

    if {"s3_0_c12_c12_5", "icc_sre_el1"} & (reads | writes):
        sys.exit("physical GIC SRE must remain host-owned")
    for world in ("HOST", "GUEST"):
        for op in ("save", "load"):
            if not re.search(rf"^\s*{op}_el1\s+{world}\s*$", switch, re.M):
                sys.exit(f"missing {op} for {world}")

    # The probe flag must branch past the guest SP store, even if register
    # allocation or the number of the local forward label changes.
    guard = (r"\bldr\s+(x\d+)\s*,\s*\[(x\d+)\s*,\s*#IN_PROBE\]\s+"
             r"cbnz\s+\1\s*,\s*(\d+)f\s+mov\s+(x\d+)\s*,\s*sp\s+"
             r"str\s+\4\s*,\s*\[\2\s*,\s*#GUEST_SP\]\s+\3:")
    if not re.search(guard, switch):
        sys.exit("missing probe guard around guest SP store")
    if not re.search(r"->exit_reason\s*=\s*GUEST_EXIT_FAILED\s*;", runtime):
        sys.exit("missing guest failure exit assignment")
    if not re.search(r"\bqueue_work_on\s*\(\s*vm\.vcpus\[0\]\.host_cpu\s*,\s*worker\s*,\s*&request\s*\)", main):
        sys.exit("expected the KO request on the configured host CPU for vCPU 0")
    if not re.search(r"hosted_queue_secondary\s*\(\s*slot->cpu->host_cpu\s*,", runtime):
        sys.exit("expected secondary work on the configured host CPU")
    if not re.search(r"cpumask_set_cpu\s*\(\s*cpu->vm->vcpus\[i\]\.host_cpu\s*,", runtime):
        sys.exit("expected peer synchronization to use host CPU IDs")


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

    loader = args.root / "loader/ko-hosted"
    runtime = source(loader / "runtime.c")
    main = source(loader / "main.c")
    switch = source(loader / "switch.S")
    check_layout(runtime, switch)
    check_switch(runtime, switch, main)

    abi = abi_macros(args.root / "abi/hosted-abi.h")
    for name, value in (("HOSTED_CALL_FAIL", "25"),
                        ("HOSTED_CALL_EVENT_POLL", "33"),
                        ("HOSTED_CALL_EVENT_EOI", "34"),
                        ("HOSTED_CALL_TLBI", "35"),
                        ("HOSTED_CALL_ICACHE", "36"),
                        ("HOSTED_CALL_SEV", "37"),
                        ("HOSTED_CALL_CONSOLE_RX", "38"),
                        ("HOSTED_CALL_VIRTIO", "40"),
                        ("HOSTED_CALL_IPI", "41"),
                        ("HOSTED_CALL_GPU_MODEL", "42"),
                        ("HOSTED_CALL_GPU", "43"),
                        ("HOSTED_CALL_LAST", "44")):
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
