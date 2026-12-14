#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the linked arm64 Image against the hosted loader's bootstrap layout."""
import argparse
from pathlib import Path
import struct


def require(ok, message):
    if not ok:
        raise SystemExit(message)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("image", type=Path)
parser.add_argument("map", type=Path)
args = parser.parse_args()
size = args.image.stat().st_size
limit = 94 << 20
require(64 <= size <= limit, "Image does not fit the loader slot")
with args.image.open("rb") as f:
    header = f.read(64)
require(header[56:60] == b"ARM\x64", "bad arm64 Image magic")
offset, extent, flags = struct.unpack_from("<QQQ", header, 8)
require(offset == 0 and flags & 7 == 2, "need little-endian 4K arm64, offset zero")
require(0 < args.map.stat().st_size <= 24 << 20, "invalid System.map size")
wanted = {"_text", "_end", "__hosted_entry", "swapper_pg_dir",
          "__pi_init_pg_dir", "__pi_init_pg_end",
          "__hosted_phys_map_start", "__hosted_phys_map_end",
          "hosted_phys_map_area"}
symbols = {}
with args.map.open(encoding="utf-8") as f:
    for line in f:
        fields = line.split()
        if len(fields) == 3 and fields[2] in wanted:
            name = fields[2]
            require(name not in symbols, f"ambiguous symbol {name}")
            symbols[name] = int(fields[0], 16)
require(symbols.keys() == wanted, f"missing symbols {wanted - symbols.keys()}")
base = symbols["_text"]
entry = symbols["__hosted_entry"] - base
root = symbols["swapper_pg_dir"] - base
require(base == 0xffffffc080000000, "unexpected KIMAGE_VADDR")
require(extent == symbols["_end"] - base and 0 < extent <= limit,
        "Image extent disagrees with System.map or overlaps loader metadata")
require(0 <= entry <= size - 4 and entry % 4 == 0, "bad hosted entry")
page = 4096
require(0 <= root <= extent - page and root % page == 0, "bad swapper root")
start = symbols["__pi_init_pg_dir"]
end = symbols["__pi_init_pg_end"]
require(start % page == end % page == 0, "early page tables must be 4 KiB aligned")
require(base <= start < end <= symbols["_end"], "bad early page table range in Image extent")
map_start = symbols["__hosted_phys_map_start"]
map_end = symbols["__hosted_phys_map_end"]
require(map_start == symbols["hosted_phys_map_area"],
        "hosted physical map symbol disagrees with its linker section")
require(map_start % page == 0 and map_start >= end and map_end <= symbols["_end"],
        "hosted physical map is outside the image or inside cleared BSS")
# 2 GiB of 4 KiB chunks (8-byte g2h) plus a two-slot-per-chunk reverse index.
require(map_end - map_start >= (8 << 20),
        "hosted physical map area is too small")
# Match patch 0017. The fixed, 2 MiB aligned image fits in one 1 GiB region.
# Reserve the root, one PMD, seven segment pages and eight switch/FDT pages,
# plus one PTE table per 2 MiB of image, including the final partial region.
pmd = 2 << 20
required = 17 + (extent + pmd - 1) // pmd
pages = (end - start) // page
require(pages >= required, f"early page table budget too small ({pages} pages, need {required})")
print(f"Image {size} bytes, extent {extent}, entry +{entry:#x}, root +{root:#x}, "
      f"early page tables {pages} pages (need {required})")
