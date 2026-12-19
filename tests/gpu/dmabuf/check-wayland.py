#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate a synthetic fullscreen Wayland run using actual linear scanout buffers."""
import argparse
import gzip
from contextlib import nullcontext
from pathlib import Path
import re
import zlib

WIDTH, HEIGHT = 1280, 720
BLACK = zlib.crc32(bytes.fromhex("000000ff") * WIDTH * HEIGHT)


def pattern(n):
    """Construct the expected opaque pixels independently of the Guest's SHM."""
    row = bytearray()
    for band in range(4):
        row += bytes(((n * 7 + 152) % 211 + 32, 43 * band + 60,
                      (n * 5 + 32) % 192 + 32, 255)) * (WIDTH // 4)
    x = n * 13 % (WIDTH - 16)
    row[x * 4:(x + 16) * 4] = bytes.fromhex("f4f4f4ff") * 16
    y = n * 7 % (HEIGHT - 12)
    return row * y + bytes.fromhex("362014ff") * (WIDTH * 12) + row * (HEIGHT - y - 12)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def compare_pixels(actual, expected, n):
    """Allow 1 LSB only toward one adjacent pixel of the *same* source frame."""
    changed = 0
    stride = WIDTH * 4
    for start in range(0, len(actual), stride):
        end = start + stride
        if actual[start:end] == expected[start:end]:
            continue
        for i in range(start, end, 4):
            if actual[i:i + 4] == expected[i:i + 4]:
                continue
            changed += 1
            rgb, target = actual[i:i + 3], expected[i:i + 3]
            x, y = (i - start) // 4, start // stride
            error = f"frame {n} at ({x}, {y}): got {rgb.hex()}, expected {target.hex()}"
            require(all(abs(a - b) <= 1 for a, b in zip(rgb, target)), error)
            neighbors = []
            if x > 0:
                neighbors.append(i - 4)
            if x < WIDTH - 1:
                neighbors.append(i + 4)
            if y > 0:
                neighbors.append(i - stride)
            if y < HEIGHT - 1:
                neighbors.append(i + stride)
            require(any(all(min(t, other) <= a <= max(t, other)
                            for a, t, other in zip(rgb, target, expected[j:j + 3]))
                        for j in neighbors), error)
    return changed


def read_capture(stream, serial, crc):
    require(stream.read(8) == serial.to_bytes(8, "little"), f"missing capture {serial}")
    raw = bytearray(stream.read(WIDTH * HEIGHT * 4))
    require(len(raw) == WIDTH * HEIGHT * 4, f"truncated capture {serial}")
    raw[3::4] = b"\xff" * (WIDTH * HEIGHT)
    require(zlib.crc32(raw) == crc, f"corrupt capture {serial}")
    return raw


def verify(log, expected, capture=None, edges=False):
    """A replayed headless front may have only its release sampled at startup."""
    phases = {"latch": {}, "release": {}}
    require("scan-check failed" not in log, "readback failed")
    for line in log.splitlines():
        if "scan-check " not in line:
            continue
        rec = re.match(r"scan-check (latch|release) serial=(\d+) slot=(\d+) rgb=([\da-f]{8})\b", line)
        require(rec, "malformed sample: " + line)
        phase, serial, slot, crc = rec.groups()
        serial, slot, crc = int(serial), int(slot), int(crc, 16)
        samples = phases[phase]
        require(0 <= slot < 3, f"invalid slot {slot}")
        require(not samples or serial == next(reversed(samples)) + 1,
                f"{phase}: non-consecutive serial {serial}")
        samples[serial] = (slot, crc)
    latch, release = phases.values()
    replay = re.findall(r"gralloc: replay serial=(\d+)", log)
    require(len(replay) <= 1, "unexpected reconnection")
    if replay:
        serial = int(replay[0])
        require(release.get(serial, (None, None))[1] == BLACK and serial not in latch,
                "initial replay did not retire black")
        del release[serial]
    require(latch and latch.keys() == release.keys(), "unpaired callbacks")
    for serial, sample in latch.items():
        require(release[serial] == sample, f"slot or pixels changed before release at {serial}")
    n = pixels = rounded = 0
    for serial, (_, crc) in latch.items():
        image = read_capture(capture, serial, crc) if capture else None
        if crc == BLACK and n in (0, len(expected)):
            continue
        require(n < len(expected), f"extra frame at serial {serial}")
        wanted = expected[n]
        if crc != wanted:
            require(edges and capture, f"frame {n}: got {crc:08x}, expected {wanted:08x}")
            pixels += compare_pixels(image, pattern(n), n)
            rounded += 1
        n += 1
    if capture:
        require(not capture.read(1), "unmatched capture")
    require(n == len(expected), f"{n} frames, expected {len(expected)}")
    return len(latch), rounded, pixels


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("log", type=Path, help="VMM stderr built with SCANOUT_TEST=1")
    p.add_argument("console", type=Path, help="Guest serial console")
    p.add_argument("--frames", type=int, default=240)
    p.add_argument("--capture", type=Path, help="gzip stream from HOSTED_SCANOUT_CAPTURE")
    p.add_argument("--edges", action="store_true", help="allow only 1 LSB toward an adjacent source pixel")
    args = p.parse_args()
    require(not args.edges or args.capture, "--edges requires --capture")
    require(1 <= args.frames <= 4096, "invalid frame count")
    log = args.log.read_text()
    console = args.console.read_text(errors="replace")
    require(f"HBUF-WAYLAND-PASS feedback={args.frames} discarded=0 " in console,
            "Wayland did not present all the requested frames")
    require("KTEST client rc=0" in console or "KTEST" not in console, "client error")
    stats = re.search(r"scanout: latched=(\d+) retired=(\d+) fences=(\d+) ignored=0 broken=0", log)
    require(stats and stats[1] == stats[2] and int(stats[3]) > 0, "scanout did not drain cleanly")
    gpu = re.search(r"kgsl: imports=\d+ peak_bytes=\d+ submits=(\d+) retired=(\d+)", log)
    require(gpu and gpu[1] == gpu[2] and int(gpu[1]) > 0, "no completed KGSL workload")
    expected = [zlib.crc32(pattern(n)) for n in range(args.frames)]
    require(len(set(expected)) == len(expected) and BLACK not in expected, "ambiguous test pattern")
    with gzip.open(args.capture) if args.capture else nullcontext() as stream:
        pairs, rounded, pixels = verify(log, expected, stream, args.edges)
    require(pairs + log.count("gralloc: replay serial=") == int(stats[1]), "unsampled latches")
    print(f"PASS: {args.frames} ordered RGB frames, {args.frames - rounded} exact, "
          f"{pixels} one-level edge differences, no changes before release, "
          f"{pairs} sampled pairs, {stats[1]} retired flips, {gpu[1]} retired KGSL submits")


if __name__ == "__main__":
    try:
        main()
    except ValueError as error:
        raise SystemExit(f"FAIL: {error}") from None
