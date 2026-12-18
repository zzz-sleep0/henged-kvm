#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate a hosted guest DTB template before the loader fills in RAM."""
import argparse
from pathlib import Path
import subprocess


def run(*args):
    result = subprocess.run(args, capture_output=True, text=True, errors="replace")
    if result.returncode:
        raise SystemExit(result.stderr.strip() or f"{args[0]} failed")
    return result.stdout


def check(dtb):
    if not 40 <= dtb.stat().st_size <= 1 << 20:
        raise SystemExit("DTB must fit the 1 MiB loader slot and contain a header")
    # Check structure and duplicate names before looking up nodes by path.
    run("dtc", "-I", "dtb", "-O", "null", "--", dtb)

    def get(node, prop):
        # Inspect exact lengths, including cell widths and string terminators.
        raw = run("fdtget", "-t", "bu", "-d", "-", "--", dtb, node, prop).strip()
        return None if raw == "-" else bytes(map(int, raw.split()))

    def expect(node, prop, value):
        if isinstance(value, str):
            expected = value.encode() + b"\0"
        else:
            expected = b"".join(cell.to_bytes(4, "big") for cell in value)
        if get(node, prop) != expected:
            raise SystemExit(f"{node} requires {prop} = {value!r}")

    memory = "/memory@0"
    cpus = [f"/cpus/cpu@{i}" for i in range(8)]
    pending = ["/"]
    seen = set()
    while pending:
        node = pending.pop()
        seen.add(node)
        name = node.rsplit("/", 1)[-1]
        kind = (get(node, "device_type") or b"").partition(b"\0")[0]
        # The loader identifies potential RAM nodes by a six-byte prefix.
        if node != memory and (name.startswith("memory") or kind == b"memory"):
            raise SystemExit(f"Unexpected memory node {node}")
        if node not in cpus and (name.partition("@")[0] == "cpu" or kind == b"cpu"):
            raise SystemExit(f"Unexpected CPU node {node}")
        for child in run("fdtget", "-l", "--", dtb, node).splitlines():
            pending.append(f"{node.rstrip('/')}/{child}")

    for node in (memory, "/cpus", *cpus):
        if node not in seen:
            raise SystemExit(f"Missing {node}")
        if get(node, "status") not in (None, b"okay\0", b"ok\0"):
            raise SystemExit(f"{node} must be enabled")
    expect("/", "compatible", "linux,hosted")
    expect("/", "#address-cells", [2])
    expect("/", "#size-cells", [2])
    expect("/chosen", "rng-seed", [0] * 8)
    for name in ("linux,initrd-start", "linux,initrd-end"):
        expect("/chosen", name, [0, 0])
    args = get("/chosen", "bootargs") or b""
    if not args.endswith(bytes(1025)) or len(args) > 2048:
        raise SystemExit("Missing bootargs padding")
    expect(memory, "device_type", "memory")
    expect(memory, "reg", [0, 0, 0, 0])
    expect("/cpus", "#address-cells", [1])
    expect("/cpus", "#size-cells", [0])
    for i, cpu in enumerate(cpus):
        expect(cpu, "device_type", "cpu")
        expect(cpu, "compatible", "arm,armv8")
        expect(cpu, "reg", [i])
        expect(cpu, "enable-method", "linux,hosted")
    print(f"{dtb} has eight Hosted CPUs and a zeroed RAM range")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    try:
        check(parser.parse_args().dtb)
    except OSError as error:
        raise SystemExit(str(error)) from None
