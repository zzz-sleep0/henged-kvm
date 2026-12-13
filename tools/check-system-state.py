#!/usr/bin/env python3
"""Static P0 checks for the hosted EL1 context contract."""
from pathlib import Path
import re
import sys

root = Path(sys.argv[1])
switch = (root / "loader/kpm-hosted/switch.S").read_text()
gtest = (root / "loader/kpm-hosted/gtest.c").read_text()
contract = root / "docs/SYSTEM-STATE-CONTRACT.md"
state_matrix = root / "docs/HOSTED-STATE-MATRIX.md"
abi_matrix = root / "docs/HOSTED-ABI-MATRIX.md"
abi = root / "abi/hosted-abi.h"

required_equ = {
    "HOST_TTBR": 0,
    "HOST_VBAR": 8,
    "HOST_SP": 16,
    "HOST_DAIF": 24,
    "GUEST_TTBR": 32,
    "GUEST_SP": 40,
    "GUEST_VBAR": 152,
    "HOST_SP_EL0": 256,
    "GUEST_SP_EL0": 264,
    "ARG1": 280,
    "ARG2": 288,
    "GUEST_SP_EL0_SAVE": 296,
    "IN_PROBE": 304,
}
for name, off in required_equ.items():
    if not re.search(rf"\.equ\s+{name},\s+{off}\b", switch):
        sys.exit(f"missing assembly offset {name}={off}")

for reg in ("ttbr1_el1", "vbar_el1", "tpidr_el0", "tpidrro_el0", "tpidr_el1", "sp_el0", "daif"):
    if f"{reg}" not in switch:
        sys.exit(f"missing system-register handling: {reg}")

for needle in (
    "IN_PROBE",
    "guest_sp_el0_save",
    "kthread_bind",
    "GUEST_EXIT_FAILED",
):
    if needle not in switch + gtest:
        sys.exit(f"missing P0 marker: {needle}")

if not contract.is_file():
    sys.exit("missing docs/SYSTEM-STATE-CONTRACT.md")
if not state_matrix.is_file():
    sys.exit("missing docs/HOSTED-STATE-MATRIX.md")
if not abi_matrix.is_file():
    sys.exit("missing docs/HOSTED-ABI-MATRIX.md")
if not abi.is_file():
    sys.exit("missing abi/hosted-abi.h")
abi_text = abi.read_text()
if not re.search(r"HOSTED_CALL_FAIL\s+25", abi_text):
    sys.exit("ABI does not define FAIL=25")
if not re.search(r"HOSTED_CALL_LAST\s+26", abi_text):
    sys.exit("ABI does not define LAST=26")

print("P0 state contract: assembly offsets, register handling, probe guard, pinning markers: OK")
