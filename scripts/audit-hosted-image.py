#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Report raw pseudo-EL2 instructions in a built hosted guest Image.

KVM/arm64 relies on EL2 traps (WFx, HVC/SMC, sysreg traps, stage-2 aborts).
This guest runs beside the host at EL1, so those operations cannot remain raw
in the guest text.  This audit is intentionally offline and deterministic:
it scans the linked Image against System.map and reports execution traps and
broadcast operations with its enclosing symbol.
"""
import argparse
import bisect
import struct
import sys
from collections import Counter
from pathlib import Path


# AArch64 fixed-word instructions.
WFI = 0xD503207F
WFE = 0xD503205F
WFIT = 0xD5031020
WFET = 0xD5031000
SEV = 0xD503209F
IC_IALLUIS = 0xD508711F


def is_hvc(word):
    return (word & 0xFFE0001F) == 0xD4000002


def is_smc(word):
    return (word & 0xFFE0001F) == 0xD4000003


def classify(word):
    if word == WFI:
        return "wfi"
    if word == WFE:
        return "wfe"
    if word & 0xFFFFFFE0 == WFIT:
        return "wfit"
    if word & 0xFFFFFFE0 == WFET:
        return "wfet"
    if word == SEV:
        return "sev"
    if word == IC_IALLUIS:
        return "ic-ialluis"
    # EL1 TLBI uses CRn=8. CRm 0..3 encode outer/inner-shareable
    # operations, including the range forms. Permit local maintenance.
    if word & 0xFFFFFC00 == 0xD5088000:
        return "tlbi-broadcast"
    if is_hvc(word):
        return "hvc"
    if is_smc(word):
        return "smc"
    return None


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


def symbol_ranges(symbols):
    addresses = [s[0] for s in symbols]
    return addresses


def enclosing(symbols, addresses, address):
    index = bisect.bisect_right(addresses, address) - 1
    if index < 0:
        return "<unknown>"
    start, kind, name = symbols[index]
    if kind not in "tTwW":
        return name
    return name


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
    by_name = {name: address for address, _kind, name in symbols}
    text = by_name.get("_text")
    etext = by_name.get("_etext")
    if text is None:
        raise SystemExit("System.map is missing _text")
    if etext is None:
        etext = text + len(data)
    if etext <= text:
        raise SystemExit("invalid _text/_etext range")
    named_ranges = (
        ("_text", "_etext", True),
        ("__inittext_begin", "__inittext_end", False),
        ("__idmap_text_start", "__idmap_text_end", False),
        ("vdso_start", "vdso_end", False),
        ("vdso32_start", "vdso32_end", False),
    )
    ranges = []
    for start_name, end_name, required in named_ranges:
        start = by_name.get(start_name)
        end = by_name.get(end_name)
        if start is None or end is None:
            if required:
                raise SystemExit(f"System.map is missing {start_name}/{end_name}")
            continue
        if end <= start:
            raise SystemExit(f"invalid {start_name}/{end_name} range")
        ranges.append((start, end))
    merged = []
    for start, end in sorted(ranges):
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    if not merged:
        raise SystemExit("no executable ranges found")
    addresses = symbol_ranges(symbols)

    counts = Counter()
    details = Counter()
    total = 0
    scanned = 0
    for start, end in merged:
        lo = max(0, start - text)
        hi = min(len(data), end - text)
        if lo >= hi:
            continue
        scanned += hi - lo
        for offset in range(lo, hi - 3, 4):
            word = struct.unpack_from("<I", data, offset)[0]
            op = classify(word)
            if op is None:
                continue
            name = enclosing(symbols, addresses, text + offset)
            counts[op] += 1
            details[(op, name)] += 1
            total += 1

    print(f"scanned {scanned} executable bytes in {len(merged)} ranges: "
          f"{total} raw pseudo-EL2 instructions")
    for op in sorted(counts):
        if counts[op]:
            print(f"  {op}: {counts[op]}")
    print("by symbol:")
    for (op, name), count in details.most_common():
        print(f"  {count:3} {op:4} {name}")

    if total and not args.report_only:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
