#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Reject guest Image text that directly touches host-owned hardware.

The hosted guest runs at EL1 beside the host; there is no EL2 trap/stage-2
capability to intercept these operations.  Host control state must therefore
be absent from the guest image:

  * GIC CPU interface registers (ICC_* and ICC_PMR_EL1);
  * generic-timer control/counter registers (CNTKCTL_EL1, CNTFRQ_EL0,
    CNTVCT_EL0, timer controls);
  * FPMR (host FP execution state is not virtualised here);
  * debug OS lock (OSLAR_EL1 / OSDLR_EL1);
  * MPAM memory-system state (MPAMIDR_EL1, MPAM1/MPAM0/MPAMSM_EL1).

The vDSO is embedded in the image and is scanned separately because it is
executed at EL0.  Data such as exception-fixup tables is outside the scanned
code ranges and can contain arbitrary instruction-looking words.

This audit is intentionally static and deterministic.  Some ID-register reads
remain allowed as read-only architectural facts; writes and timer/GIC control
accesses are not.
"""
import argparse
import bisect
import struct
import sys
from collections import Counter
from pathlib import Path


MRS_PATTERN = 0xD5200000
MSR_PATTERN = 0xD5000000
SYSREG_MASK = 0xFFE00000
RT_MASK = 0x1F
SYSREG_MASK16 = 0xFFFF

VBAR_EL1 = 0xC600
FPMR = (3 << 14) | (3 << 11) | (4 << 7) | (4 << 3) | 2
OSLAR_EL1 = (2 << 14) | (0 << 11) | (1 << 7) | (0 << 3) | 4
OSDLR_EL1 = (2 << 14) | (0 << 11) | (1 << 7) | (3 << 3) | 4
MPAMIDR_EL1 = (3 << 14) | (0 << 11) | (10 << 7) | (4 << 3) | 4
MPAM1_EL1 = (3 << 14) | (0 << 11) | (10 << 7) | (5 << 3) | 0
MPAM0_EL1 = (3 << 14) | (0 << 11) | (10 << 7) | (5 << 3) | 1
MPAMSM_EL1 = (3 << 14) | (0 << 11) | (10 << 7) | (5 << 3) | 3


def load_symbols(path):
    symbols = []
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) != 3:
            continue
        try:
            address = int(fields[0], 16)
        except ValueError:
            continue
        symbols.append((address, fields[1], fields[2]))
    symbols.sort()
    return symbols


def classify(sid):
    op0 = (sid >> 14) & 0x3
    op1 = (sid >> 11) & 0x7
    crn = (sid >> 7) & 0xF
    crm = (sid >> 3) & 0xF
    op2 = sid & 0x7

    # The GIC CPU interface is S3_0_C12_*; VBAR_EL1 shares that encoding.
    if op0 == 3 and op1 == 0 and crn == 12 and sid != VBAR_EL1:
        return "gic"
    if op0 == 3 and op1 == 0 and crn == 4 and crm == 6 and op2 == 0:
        return "gic-pmr"
    # MPAM memory-system registers occupy S3_0_C10_C4/C5 and
    # S3_4_C10_C4/C5/C6.  MAIR/AMAIR (C2/C3) are architecture context and
    # are not MPAM.
    if op0 == 3 and crn == 10 and (
            (sid in (MPAMIDR_EL1, MPAM1_EL1, MPAM0_EL1, MPAMSM_EL1)) or
            (op1 == 4 and crm in (4, 5, 6))):
        return "mpam"
    # Generic timer counters and controls are S3_3_C14_*; CNTKCTL is
    # S3_0_C14_C1_*.  Both belong to the host.
    if op0 == 3 and crn == 14 and op1 in (0, 3):
        return "timer"
    if sid == FPMR:
        return "fpmr"
    if sid in (OSLAR_EL1, OSDLR_EL1):
        return "oslock"
    return None


def scan_range(data, base_address, start_address, end_address, symbols,
                addresses, hits):
    start = max(0, start_address - base_address)
    end = min(len(data), end_address - base_address)
    for offset in range(start, end - 3, 4):
        word = struct.unpack_from("<I", data, offset)[0]
        top = word & SYSREG_MASK
        if top == MRS_PATTERN:
            op = "mrs"
        elif top == MSR_PATTERN:
            op = "msr"
        else:
            continue
        sid = (word >> 5) & SYSREG_MASK16
        kind = classify(sid)
        if kind is None:
            continue
        address = base_address + offset
        index = bisect.bisect_right(addresses, address) - 1
        if index >= 0:
            symaddr = symbols[index][0]
            symbol = symbols[index][2]
        else:
            symaddr = address
            symbol = "<unknown>"
        hits.append((kind, op, address, symbol, address - symaddr, sid,
                     word & RT_MASK))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("symbols", type=Path)
    parser.add_argument("--report-only", action="store_true",
                        help="always exit zero after printing findings")
    args = parser.parse_args()

    data = args.image.read_bytes()
    if len(data) < 4:
        raise SystemExit("Image is too small")
    symbols = load_symbols(args.symbols)
    addresses = [s[0] for s in symbols]
    by_name = {name: address for address, _kind, name in symbols}

    base = by_name.get("_text")
    etext = by_name.get("_etext")
    if base is None or etext is None:
        raise SystemExit("System.map is missing _text or _etext")
    if etext <= base:
        raise SystemExit("invalid _text/_etext range")

    hits = []
    scan_range(data, base, base, etext, symbols, addresses, hits)
    for first, last in (("__inittext_begin", "__inittext_end"),
                        ("__idmap_text_start", "__idmap_text_end")):
        if first in by_name and last in by_name:
            scan_range(data, base, by_name[first], by_name[last], symbols, addresses, hits)
    vdso_start = by_name.get("vdso_start")
    vdso_end = by_name.get("vdso_end")
    if vdso_start is not None and vdso_end is not None and vdso_end > vdso_start:
        scan_range(data, base, vdso_start, vdso_end, symbols, addresses, hits)
    vdso32_start = by_name.get("vdso32_start")
    vdso32_end = by_name.get("vdso32_end")
    if (vdso32_start is not None and vdso32_end is not None and
            vdso32_end > vdso32_start):
        scan_range(data, base, vdso32_start, vdso32_end, symbols, addresses,
                   hits)

    counts = Counter(kind for kind, *_rest in hits)
    print(f"scanned guest text: {len(hits)} forbidden host-hardware "
          f"instruction(s)")
    if counts:
        print("  by kind: " + ", ".join(
            f"{kind}={count}" for kind, count in sorted(counts.items())))
    for kind, op, address, symbol, offset, sid, rt in hits:
        print(f"  {kind:8s} {op} {address:#x} {symbol}+0x{offset:x} "
              f"sysreg={sid:#x} rt=x{rt}")

    if hits and not args.report_only:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
