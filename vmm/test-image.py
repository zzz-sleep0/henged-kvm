# SPDX-License-Identifier: GPL-2.0-only
import fcntl
import pathlib
import struct
import subprocess
import tempfile

exe = pathlib.Path('hosted').resolve()
with tempfile.TemporaryDirectory() as root:
    root = pathlib.Path(root)
    machine = root / 'machine'
    machine.mkdir()
    def disk(*args, ok=True):
        result = subprocess.run([exe, 'disk', *args], cwd=machine, capture_output=True)
        assert (result.returncode == 0) == ok, (args, result.stdout, result.stderr)

    raw = root / 'test disk.raw'
    data = bytearray(65536)
    data[1080:1082] = b'\x53\xef'
    raw.write_bytes(data)
    disk('import', '../bad', raw, ok=False)
    disk('import', 'raw', raw)
    disk('import', 'raw', raw, ok=False)
    disk('use', 'raw')
    disk('delete', 'raw', 'confirm', ok=False)
    disk('default')
    disk('delete', 'raw', 'confirm')
    src = root / 'source.qcow2'
    c = 65536
    img = bytearray(4*c)
    struct.pack_into('>IIQIIQIIQ', img, 0, 0x514649fb, 3, 0, 0, 16, 2*c, 0, 1, c)
    struct.pack_into('>II', img, 96, 4, 104)
    struct.pack_into('>Q', img, c, 2*c)
    struct.pack_into('>Q', img, 2*c, 3*c)
    img[3*c:] = data
    src.write_bytes(img)
    disk('import', 'arch', src)
    disk('use', 'arch')
    disk('list')
    copy = root / 'disks/arch'
    assert copy.read_bytes()[-2*c:] == data + bytes(c)
    assert src.read_bytes() == img
    with (machine / 'pid').open('r') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        disk('default', ok=False)
    disk('default')
    with copy.open('r+b') as f:
        f.seek(c)
        f.write(bytes(8))
    disk('use', 'arch', ok=False)
    for off in (8, 32, 60, 72, 2*c):
        bad = img.copy()
        bad[off] = 0x40
        src.write_bytes(bad)
        disk('import', 'bad', src, ok=False)
        assert not (root / 'disks/bad').exists()
print('PASS raw/QCOW2 import, selection, lock, metadata rejection and deletion')
