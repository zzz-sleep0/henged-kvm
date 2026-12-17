#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Report guest config options that expose host-owned hardware or firmware.

This is the config half of the KVM/EL2 coverage audit.  Native Linux drivers
for GIC, timers, PMU/CoreSight, Xen/physical virtio transports, PSCI/SMCCC and host SMP assumptions
must not be reachable from a hosted guest.  The script is read-only; it does
not modify .config.
"""
import argparse
import re
import sys
from pathlib import Path


# Exact CONFIG_ names that must not be enabled in the hosted guest profile.
EXACT = {
    "CONFIG_ARM_GIC": "physical GIC driver",
    "CONFIG_ARM_GIC_V3": "physical GICv3 driver",
    "CONFIG_ARM_GIC_V3_ITS": "physical GIC ITS driver",
    "CONFIG_ARM_GIC_V5": "physical GICv5 driver",
    "CONFIG_ARM_ARCH_TIMER": "architected physical timer",
    "CONFIG_ARM_ARCH_TIMER_MEMORY_MAPPED": "memory-mapped arch timer",
    "CONFIG_PERF_EVENTS": "hardware perf events",
    "CONFIG_ARM_PMU": "hardware PMU driver",
    "CONFIG_ARM_PMUV3": "hardware PMUv3 driver",
    "CONFIG_ARM_SPE_PMU": "hardware SPE driver",
    "CONFIG_CORESIGHT": "CoreSight trace drivers",
    "CONFIG_XEN": "Xen guest/host interface",
    "CONFIG_COMPAT": "AArch32 compat execution",
    "CONFIG_KERNEL_MODE_NEON": "kernel-mode FP/SIMD without switch save",
    "CONFIG_ARM_PSCI_FW": "PSCI firmware interface",
    "CONFIG_ARM_SMCCC_SOC_ID": "SMCCC SoC ID call",
    "CONFIG_HW_RANDOM_ARM_SMCCC_TRNG": "SMCCC TRNG call",
    "CONFIG_ARM_SDE_INTERFACE": "SDEI firmware interface",
    "CONFIG_CPU_MITIGATIONS": "firmware mitigation callbacks",
}

# Prefix groups that need an explicit review rather than a blanket allow.
PREFIXES = {
    "CONFIG_ARM_GIC_": "GIC platform code",
    "CONFIG_CORESIGHT_": "CoreSight sub-driver",
    "CONFIG_XEN_": "Xen sub-driver",
    "CONFIG_VIRTIO_": "virtio front-end",
    "CONFIG_HW_RANDOM_": "hardware RNG driver",
    "CONFIG_ARM64_ERRATUM_": "arm64 erratum callback",
}


def parse_config(path):
    config = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line.startswith("CONFIG_") and "=" in line:
            key, value = line.split("=", 1)
            config[key] = value
        elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
            config[line[2:-11]] = "n"
    return config


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("--report-only", action="store_true")
    args = parser.parse_args()
    config = parse_config(args.config)
    findings = []

    for key, reason in sorted(EXACT.items()):
        if config.get(key) not in (None, "n"):
            findings.append((key, config[key], reason))

    for key, value in sorted(config.items()):
        if key in {"CONFIG_VIRTIO_HOSTED", "CONFIG_VIRTIO_MENU", "CONFIG_VIRTIO_ANCHOR",
                   "CONFIG_VIRTIO_BLK", "CONFIG_VIRTIO_NET"}:
            continue
        if value in (None, "n"):
            continue
        for prefix, reason in PREFIXES.items():
            if key.startswith(prefix) and key not in EXACT:
                findings.append((key, value, reason))
                break

    nr_cpus = config.get("CONFIG_NR_CPUS")
    if nr_cpus and nr_cpus.isdigit() and int(nr_cpus) > 2:
        findings.append(("CONFIG_NR_CPUS", nr_cpus, "single-vCPU guest profile (DT has one CPU)"))

    if not findings:
        print("No host-facing config options found")
        return 0
    print(f"Found {len(findings)} host-facing config option(s):")
    for key, value, reason in findings:
        print(f"  {key}={value}: {reason}")
    return 0 if args.report_only else 1


if __name__ == "__main__":
    sys.exit(main())
