#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check firmware against the linked KO and optionally publish one complete set."""
import argparse
import hashlib
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CHECKER = ROOT / 'tools/check-ko.py'
checker = runpy.run_path(str(CHECKER))
Module = checker['Module']
RECORD = struct.Struct('<32sQ32s')
NAMES = ('Image', 'System.map', 'guest.dtb')
PROGRAM = struct.Struct('<IIQQQQQQ')
PT_LOAD, PT_DYNAMIC, PT_INTERP, PF_X = 1, 2, 3, 1


def verify_vmm(data):
    # Android has no glibc interpreter. Require a complete static executable.
    header = checker['ELF_HEADER'].unpack_from(data)
    ident, kind, arch, version, entry, off = header[:6]
    size, count = header[9:11]
    if (ident[:7] != b'\x7fELF\x02\x01\x01' or
            (kind, arch, version) != (2, checker['EM_AARCH64'], 1) or
            size != PROGRAM.size or off + count * size > len(data)):
        raise ValueError('Expected an ARM64 executable for hosted')
    executable = False
    for index in range(count):
        typ, flags, pos, va, _, filesz, memsz, _ = PROGRAM.unpack_from(data, off + size * index)
        if typ in (PT_INTERP, PT_DYNAMIC):
            raise ValueError('Expected a statically linked hosted')
        if typ == PT_LOAD:
            if filesz > memsz or pos + filesz > len(data):
                raise ValueError('Invalid hosted load segment')
            if flags & PF_X and va <= entry < va + filesz:
                executable = True
    if not executable:
        raise ValueError('Missing hosted executable entry point')


def verify(ko, sources):
    data = ko.read_bytes()
    module = Module(data)
    records = module.section('.hosted_files')
    if len(records) != len(NAMES) * RECORD.size:
        sys.exit('Unexpected .hosted_files size')
    declarations = sorted(field[9:] for field in module.section('.modinfo').split(b'\0')
                          if field.startswith(b'firmware='))
    if declarations != sorted(f'hosted-linux-guest/{name}'.encode() for name in NAMES):
        sys.exit('Unexpected MODULE_FIRMWARE declarations')
    rows = [f'{hashlib.sha256(data).hexdigest()}  hosted_guest.ko']
    for name, path, record in zip(NAMES, sources, RECORD.iter_unpack(records), strict=True):
        rel = f'hosted-linux-guest/{name}'
        with path.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').digest()
        expected = (rel.encode().ljust(32, b'\0'), path.stat().st_size, digest)
        if record != expected:
            sys.exit(f'Firmware mismatch between {ko} and {path}')
        rows.append(f'{digest.hex()}  {rel}')
    print('Verified all three firmware names, sizes and SHA-256 digests in the linked KO')
    return '\n'.join(rows) + '\n'


def checksum(path):
    with path.open('rb') as data:
        return f'{hashlib.file_digest(data, "sha256").hexdigest()}  {path.name}\n'


def bundle(ko, sources, output, kmi, kdir, vmm):
    if output.exists():
        sys.exit(f'Refusing to replace existing bundle directory {output}')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / 'bundle'
        fw = stage / 'hosted-linux-guest'
        fw.mkdir(parents=True)
        copy = stage / 'hosted_guest.ko'
        shutil.copyfile(ko, copy)
        paths = [fw / name for name in NAMES]
        for src, dest in zip(sources, paths, strict=True):
            shutil.copyfile(src, dest)
        checksums = verify(copy, paths)
        if kmi:
            command = [sys.executable, CHECKER, copy, kdir, '--kmi', kmi]
            for snapshot in sorted((kdir / 'gki-abi').glob('gki-*')):
                command.extend(['--gki', snapshot])
            if subprocess.run(command).returncode:
                sys.exit(f'Rejected {kmi} module')
            marker = stage / 'kernel'
            marker.write_text(kmi + '\n', encoding='ascii')
            checksums += checksum(marker)
        if vmm:
            # Android root filesystems are supplied by the user, never bundled.
            stage.chmod(0o700)
            binary = stage / 'hosted'
            shutil.copyfile(vmm, binary)
            binary.chmod(0o700)
            verify_vmm(binary.read_bytes())
            firmware = stage / 'input'
            with firmware.open('wb') as image:
                for path in paths:
                    with path.open('rb') as source:
                        shutil.copyfileobj(source, image)
            shutil.rmtree(fw)
            checksums = ''.join(map(checksum, [binary, firmware, copy, marker]))
        (stage / 'SHA256SUMS').write_text(checksums, encoding='ascii')
        stage.rename(output)
    print(f'Bundle written to {output}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ko', type=Path)
    parser.add_argument('guest', type=Path)
    parser.add_argument('dtb', type=Path)
    parser.add_argument('--output', type=Path, help='new bundle directory, omit to check only')
    parser.add_argument('--kmi', choices=checker['SUPPORTED_KMIS'])
    parser.add_argument('--kdir', type=Path, help='verified build tree with gki-abi/gki-*')
    parser.add_argument('--vmm', type=Path, help='assemble a ready-to-install machine directory')
    args = parser.parse_args()
    if bool(args.kmi) != bool(args.kdir) or (args.kmi and not args.output) or (args.vmm and not args.kmi):
        parser.error('release bundles need --output, --kmi and --kdir together')
    inputs = [args.guest / 'arch/arm64/boot/Image', args.guest / 'System.map', args.dtb]
    try:
        if args.output:
            bundle(args.ko, inputs, args.output, args.kmi, args.kdir, args.vmm)
        else:
            verify(args.ko, inputs)
    except (OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
