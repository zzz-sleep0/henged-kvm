#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check an uncompressed arm64 Linux module against its kernel build tree offline."""
import argparse
from collections import namedtuple
from pathlib import Path
import re
import struct
import sys


# ELF64 little-endian layouts. Read sections directly so a host cross toolchain
# and locale-dependent readelf output are unnecessary.
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
SECTION = struct.Struct("<IIQQQQIIQQ")
SYMBOL = struct.Struct("<IBBHQQ")
Section = namedtuple("Section", "name kind flags addr offset size link info align entsize")
ET_REL, EM_AARCH64 = 1, 183
SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB = 1, 2, 3
STB_GLOBAL, STT_FUNC = 1, 2
SHF_ALLOC, SHF_EXECINSTR = 2, 4
SUPPORTED_KMIS = ("android14-6.1", "android15-6.6")


def check_target(kmi, release, config):
    """Reject a wrong target label or a build the EL1 backend cannot use."""
    android, branch = kmi.split("-")
    tags = [field for field in release.split("-") if field.startswith("android")]
    if not re.match(re.escape(branch) + r"\.[0-9]+", release) or tags not in ([], [android]):
        raise ValueError(f"KMI {kmi} does not match build release {release}")
    required = {"CONFIG_ARM64=y", "CONFIG_ARM64_4K_PAGES=y", "CONFIG_ARM64_VA_BITS=39",
                "CONFIG_SMP=y", "CONFIG_MODULE_UNLOAD=y", "CONFIG_MODVERSIONS=y",
                "CONFIG_DEBUG_INFO_BTF_MODULES=y"}
    if required - config:
        raise ValueError("unsupported host config, need " + ", ".join(sorted(required - config)))


def string_at(data, offset):
    end = data.find(b"\0", offset)
    if end < 0:
        raise ValueError("invalid or unterminated ELF string")
    return data[offset:end].decode("ascii")


class Module:
    def __init__(self, data):
        self.data = data
        if len(data) < ELF_HEADER.size:
            raise ValueError("truncated ELF64 header")
        (ident, kind, arch, version, _, _, offset, _, size, _, _, stride,
         count, names) = ELF_HEADER.unpack_from(data)
        if (ident[:7] != b"\x7fELF\x02\x01\x01" or kind != ET_REL or arch != EM_AARCH64
                or version != 1 or size != ELF_HEADER.size):
            raise ValueError("expected a little-endian ELF64 AArch64 relocatable object")
        if stride != SECTION.size or offset + count * stride > len(data):
            raise ValueError("invalid ELF section table")
        self.sections = [Section._make(SECTION.unpack_from(data, offset + i * stride))
                         for i in range(count)]
        strings = self.contents(names, SHT_STRTAB)
        self.names = [string_at(strings, sh.name) for sh in self.sections]

    def contents(self, index, kind):
        if index >= len(self.sections):
            raise ValueError(f"invalid ELF section index {index}")
        sh = self.sections[index]
        if sh.kind != kind or sh.offset + sh.size > len(self.data):
            raise ValueError(f"invalid ELF section {index}")
        return self.data[sh.offset:sh.offset + sh.size]

    def index(self, name):
        if self.names.count(name) != 1:
            raise ValueError(f"expected one {name} section")
        return self.names.index(name)

    def section(self, name, *, allocated=True):
        # The kernel's find_sec() ignores sections without SHF_ALLOC. BTF
        # is located separately and can be present without this flag.
        index = self.index(name)
        if allocated and not self.sections[index].flags & SHF_ALLOC:
            raise ValueError(f"{name} section lacks SHF_ALLOC")
        return self.contents(index, SHT_PROGBITS)

    def check_symbols(self, vtee=False):
        index = self.index(".symtab")
        sh = self.sections[index]
        if sh.entsize != SYMBOL.size or sh.size % SYMBOL.size:
            raise ValueError("invalid ELF symbol table")
        names = self.contents(sh.link, SHT_STRTAB)
        imports = set()
        entries = {"init_module", "cleanup_module"}
        if vtee:
            entries.update({"vt_service_dispatch", "vt_open_group", "vt_check_group",
                            "vt_close", "vt_group_submit", "vt_group_lifecycle",
                            "vt_group_revoke", "vt_group_quarantine", "vt_console_push",
                            "vt_secondary", "vt_submit", "vt_ipi_send", "vt_tick"})
        else:
            entries.update({"hv_classify", "hv_gpr_fields", "hv_translate_emit", "hv_translate_place",
                            "hv_translate_block", "hv_emit_a64", "hv_dispatch", "hv_sp_switch",
                            "hv_take_exception", "hv_eret", "hv_wait_ready", "hosted_dbt_resume", "dbt_bus_reset",
                            "dbt_bus_complete", "henge_map", "henge_set_slot", "henge_reg_ioctl",
                            "henge_irqfd", "henge_ioeventfd", "henge_routes", "henge_msi", "dbt_its_msi"})
        layout = {}
        symbols = self.contents(index, SHT_SYMTAB)
        for offset, info, _, target, value, size in SYMBOL.iter_unpack(symbols):
            if info >> 4 != STB_GLOBAL:  # Exclude local and weak symbols.
                continue
            name = string_at(names, offset)
            if vtee and name.startswith(("hv_", "henge_", "dbt_", "hosted_")):
                raise ValueError(f"unexpected legacy symbol in vTEE module: {name}")
            if not target:
                imports.add(name)
            elif name in {"switch_blob_start", "switch_blob_end", "switch_guest_call",
                          "irq_stub_blob_start", "irq_stub_blob_end", "hosted_return_gate",
                          "hv_enter_native", "hv_test_enter", "hv_test_publish", "hosted_dbt_ioctl", "hosted_dbt_run", "hosted_dbt_prepare",
                          "dbt_firmware_mmio", "dbt_blk_mmio", "hosted_dbt_receive"}:
                layout[name] = (target, value)
            elif name in entries and (info & 15) == STT_FUNC:
                code = self.contents(target, SHT_PROGBITS)
                executable = SHF_ALLOC | SHF_EXECINSTR
                if (self.sections[target].flags & executable == executable
                        and value < len(code) and value + size <= len(code)):
                    entries.remove(name)
        if entries:
            raise ValueError(f"missing module function(s) {', '.join(sorted(entries))}")
        if layout:
            raise ValueError("Henge module contains legacy switch, private ioctl or offline board symbols")
        return imports


def version_records(module, extended):
    if extended:
        names = module.section("__version_ext_names")
        crcs = module.section("__version_ext_crcs")
        symbols = names.rstrip(b"\0").split(b"\0")
        if not names.endswith(b"\0") or len(symbols) * 4 != len(crcs):
            raise ValueError("inconsistent extended module version tables")
        for name, (crc,) in zip(symbols, struct.iter_unpack("<I", crcs)):
            yield name.decode("ascii"), crc
    else:
        # struct modversion_info on arm64 is unsigned long crc + char name[56].
        records = module.section("__versions")
        if not records or len(records) % 64:
            raise ValueError("empty or malformed __versions CRC table")
        for crc, name in struct.iter_unpack("<Q56s", records):
            yield string_at(name, 0), crc


def check_versions(module, extended, required, symvers):
    actual = {}
    for name, crc in version_records(module, extended):
        if not name or name in actual:
            raise ValueError(f"empty or duplicate CRC record for {name!r}")
        actual[name] = crc
    expected = {}
    with symvers.open(encoding="utf-8") as exports:
        for line in exports:
            fields = line.split()
            if len(fields) >= 2 and fields[1] in required:
                name = fields[1]
                crc = int(fields[0], 16)
                if expected.setdefault(name, crc) != crc:
                    raise ValueError(f"conflicting Module.symvers CRCs for {name}")
    for name in sorted(required):
        if name not in actual:
            raise ValueError(f"missing module CRC for {name}")
        if name not in expected:
            raise ValueError(f"missing Module.symvers CRC for {name}")
        if actual[name] != expected[name]:
            raise ValueError(f"{name} CRC mismatch, module={actual[name]:#010x}, "
                             f"Module.symvers={expected[name]:#010x}")
    return actual


def check_gki(directory, required, crcs):
    """Compare imported symbol CRCs with Android's arm64 text STG snapshot."""
    stg = (directory / "abi_gki_aarch64.stg").read_text(encoding="utf-8")
    found = set()
    for record in re.findall(r'^elf_symbol \{([^}]+)\}', stg, re.M):
        fields = dict(re.findall(r'^  (name|is_defined|crc): "?([^"\s]+)', record, re.M))
        name = fields.get("name")
        if name not in required or fields.get("is_defined") != "true":
            continue
        if "crc" not in fields or int(fields["crc"], 16) != crcs[name]:
            raise ValueError(f"GKI CRC mismatch for {name} in {directory}")
        found.add(name)
    if required - found:
        raise ValueError(f"missing GKI symbols in {directory}: {', '.join(sorted(required - found))}")


def expected_vermagic(kdir, config):
    # Match include/linux/vermagic.h and arch/arm64/include/asm/vermagic.h.
    release = (kdir / "include/config/kernel.release").read_text(encoding="ascii").strip()
    if not release:
        raise ValueError("empty kernel.release")
    fields = [release]
    if "CONFIG_SMP=y" in config:
        fields.append("SMP")
    if "CONFIG_PREEMPT_BUILD=y" in config:
        fields.append("preempt")
    elif "CONFIG_PREEMPT_RT=y" in config:
        fields.append("preempt_rt")
    if "CONFIG_MODULE_UNLOAD=y" in config:
        fields.append("mod_unload")
    if "CONFIG_MODVERSIONS=y" in config:
        fields.append("modversions")
    fields.append("aarch64")
    magic = " ".join(fields)
    if "CONFIG_RANDSTRUCT=y" in config:
        header = kdir / "include/generated/randstruct_hash.h"
        match = re.search(r'^#define\s+RANDSTRUCT_HASHED_SEED\s+"([0-9a-fA-F]+)"',
                          header.read_text(encoding="ascii"), re.M)
        if not match:
            raise ValueError(f"missing RANDSTRUCT_HASHED_SEED in {header}")
        # MODULE_ARCH_VERMAGIC has no trailing space on arm64.
        magic += "RANDSTRUCT_" + match[1]
    return magic


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path, metavar="MODULE.ko")
    parser.add_argument("kdir", type=Path, metavar="KDIR")
    parser.add_argument("--kmi", choices=SUPPORTED_KMIS, help="validate a GKI release target")
    parser.add_argument("--gki", type=Path, action="append", default=[], metavar="ANDROID_DIR",
                        help="compare CRCs with abi_gki_aarch64.stg in ANDROID_DIR (repeatable)")
    parser.add_argument("--vtee", action="store_true", help="check the standalone vTEE service")
    args = parser.parse_args()
    module = Module(args.module.read_bytes())
    if not module.section(".gnu.linkonce.this_module"):
        sys.exit("empty .gnu.linkonce.this_module section")
    imports = module.check_symbols(args.vtee)
    config = set((args.kdir / ".config").read_text(encoding="utf-8").splitlines())
    expected = expected_vermagic(args.kdir, config)
    if args.kmi:
        check_target(args.kmi, expected.split()[0], config)
        if not args.gki:
            sys.exit("KMI release check requires a GKI ABI snapshot")
    info = module.section(".modinfo").split(b"\0")
    magic = [s.split(b"=", 1)[1].decode("ascii") for s in info if s.startswith(b"vermagic=")]
    errors = []
    if magic != [expected]:
        errors.append(f"vermagic mismatch, module={magic!r}, expected={expected!r}")
    checks = ["ELF64 AArch64", ".gnu.linkonce.this_module", f"vermagic {expected}",
              "init_module", "cleanup_module"]
    if "CONFIG_MODVERSIONS=y" in config:
        required = imports | {"module_layout"}
        try:
            crcs = check_versions(module, "CONFIG_EXTENDED_MODVERSIONS=y" in config,
                                  required, args.kdir / "Module.symvers")
            checks.append(f"{len(required)} CRCs including module_layout")
            for directory in args.gki:
                check_gki(directory, required, crcs)
                checks.append(f"GKI STG CRCs {directory}")
        except ValueError as error:
            errors.append(str(error))
    elif args.gki:
        errors.append("GKI CRC comparison requires CONFIG_MODVERSIONS=y")
    if "CONFIG_DEBUG_INFO_BTF_MODULES=y" in config:
        if ".BTF" not in module.names or not module.section(".BTF", allocated=False):
            errors.append("missing or empty .BTF section")
        checks.append(".BTF")
    if errors:
        sys.exit("\n".join(errors))
    print(f"{args.module} passed offline checks ({', '.join(checks)})")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
