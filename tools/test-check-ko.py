#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise check-ko.py offline with a known-good CONFIG_MODVERSIONS module."""
import argparse
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile


CHECKER = Path(__file__).with_name("check-ko.py")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path, metavar="MODULE.ko")
    parser.add_argument("kdir", type=Path, metavar="KDIR")
    args = parser.parse_args()
    config = (args.kdir / ".config").read_text(encoding="utf-8").splitlines()
    if "CONFIG_MODVERSIONS=y" not in config:
        parser.error("test fixture requires CONFIG_MODVERSIONS=y")
    original = args.module.read_bytes()

    with tempfile.TemporaryDirectory() as tmp:
        sample = Path(tmp) / "test.ko"

        def check(label, data, error=None, extra=()):
            sample.write_bytes(data)
            result = subprocess.run([sys.executable, CHECKER, sample, args.kdir, *extra],
                                    text=True, capture_output=True)
            expected = 0 if error is None else 1
            if result.returncode != expected or (error and error not in result.stderr):
                sys.exit(f"FAIL {label} (exit {result.returncode})\n{result.stdout}{result.stderr}")
            print(f"PASS {label}")

        check("valid module", original)
        # Use the ELF reader only to locate fields. Exercise the CLI for every case.
        elf = runpy.run_path(str(CHECKER))
        module = elf["Module"](original)
        extended = "CONFIG_EXTENDED_MODVERSIONS=y" in config
        tables = ["__version_ext_names", "__version_ext_crcs"] if extended else ["__versions"]
        versions = module.sections[module.index(tables[0])]
        headers = elf["ELF_HEADER"].unpack_from(original)[6]

        def change_section(section_name, **changes):
            index = module.index(section_name)
            data = bytearray(original)
            sh = module.sections[index]._replace(**changes)
            layout = elf["SECTION"]
            layout.pack_into(data, headers + index * layout.size, *sh)
            return data

        descriptor = ".gnu.linkonce.this_module"
        for section in [descriptor, ".modinfo", *tables]:
            missing = change_section(section, name=0)
            check(f"missing {section}", missing, f"expected one {section} section")
            flags = module.sections[module.index(section)].flags & ~elf["SHF_ALLOC"]
            check(f"unallocated {section}", change_section(section, flags=flags),
                  f"{section} section lacks SHF_ALLOC")
        check("empty module descriptor", change_section(descriptor, size=0),
              f"empty {descriptor} section")
        if "CONFIG_DEBUG_INFO_BTF_MODULES=y" in config:
            check("empty .BTF", change_section(".BTF", size=0), "missing or empty .BTF")
        if not extended:
            check("empty CRC table", change_section("__versions", size=0),
                  "empty or malformed __versions")

        records = [name for name, _ in elf["version_records"](module, extended)]
        for symbol in ["module_layout"] + sorted(module.check_symbols())[:1]:
            index = records.index(symbol)
            if extended:
                crcs = module.sections[module.index("__version_ext_crcs")]
                crc_offset = crcs.offset + index * 4
                name_offset = versions.offset + sum(len(s) + 1 for s in records[:index])
            else:
                crc_offset = versions.offset + index * 64
                name_offset = crc_offset + 8
            absent = bytearray(original)
            absent[name_offset] = ord("!")
            check(f"missing {symbol}", absent, f"missing module CRC for {symbol}")
            corrupt = bytearray(original)
            corrupt[crc_offset] ^= 1
            check(f"wrong {symbol} CRC", corrupt, f"{symbol} CRC mismatch")

        # Synthetic GKI reference, including weak definitions in the snapshot.
        directory = Path(tmp)
        stg = directory / "abi_gki_aarch64.stg"
        flags = ("--gki", directory)
        entries = [f'elf_symbol {{\n  name: "{name}"\n  is_defined: true\n'
                   f'  binding: WEAK\n  crc: {crc:#x}\n}}\n'
                   for name, crc in elf["version_records"](module, extended)]
        stg.write_text("".join(entries))
        check("valid GKI reference", original, extra=flags)
        release = (args.kdir / "include/config/kernel.release").read_text().strip()
        for target in elf["SUPPORTED_KMIS"]:
            if release.startswith(target.split("-")[1] + "."):
                check("KMI release " + target, original, extra=[*flags, "--kmi", target])
                check("missing KMI snapshot", original, "requires a GKI ABI snapshot",
                      ["--kmi", target])
            else:
                check("wrong release " + target, original, "does not match build release",
                      [*flags, "--kmi", target])
        # Protected exports do not describe which symbols this module imports.
        (directory / "abi_gki_protected_exports_aarch64").write_text("module_layout\n")
        check("GKI import unaffected by export list", original, extra=flags)
        stg.write_text("")
        check("missing GKI symbols", original, "missing GKI symbols", flags)
        layout = records.index("module_layout")
        entries[layout] = entries[layout].replace("  crc: 0x", "  crc: 0x1", 1)
        stg.write_text("".join(entries))
        check("wrong GKI CRC", original, "GKI CRC mismatch", flags)

        info = module.sections[module.index(".modinfo")]
        fields = module.section(".modinfo").split(b"\0")
        magic = next(f for f in fields if f.startswith(b"vermagic="))
        offset = info.offset + module.section(".modinfo").index(magic) + len(b"vermagic=")
        # Change one token at a time, retaining the release for every flag test.
        for token in magic[len(b"vermagic="):].split():
            corrupt = bytearray(original)
            corrupt[offset] ^= 1
            check(f"wrong vermagic token {token.decode('ascii')}", corrupt, "vermagic mismatch")
            offset += len(token) + 1


if __name__ == "__main__":
    main()
