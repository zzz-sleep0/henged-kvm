#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate the second VKMS frame after extraction from the disposable disk."""
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("frame", type=Path)
parser.add_argument("width", type=int)
parser.add_argument("height", type=int)
args = parser.parse_args()
if not (0 < args.width <= 8192 and 0 < args.height <= 8192):
    parser.error("invalid dimensions")
with args.frame.open("rb") as f:
    for y in range(args.height):
        expected = b"".join(bytes((255, y & 255, x & 255, 0))
                            for x in range(args.width))
        if f.read(len(expected)) != expected:
            raise SystemExit(f"unexpected pixels in row {y}")
    if f.read(1):
        raise SystemExit("trailing data")
print(f"PASS {args.width}x{args.height} XRGB8888")
