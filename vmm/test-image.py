# SPDX-License-Identifier: GPL-2.0-only
import fcntl
import pathlib
import struct
import sys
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
    # Single Linux filesystem in a GPT disk with a compressed first cluster.
    import zlib
    payload = bytearray(c)
    payload[1024:1040] = bytes.fromhex('af3dc60f838472478e793d69d8477de4')
    struct.pack_into('<QQ', payload, 1056, 40, 210)
    struct.pack_into('<8sIIIIQQQQ16sQIII', payload, 512, b'EFI PART', 65536,
                     92, 0, 0, 1, 255, 34, 222, bytes(16), 2, 128, 128,
                     zlib.crc32(payload[1024:17408]))
    struct.pack_into('<I', payload, 528, zlib.crc32(payload[512:604]))
    payload[40*512+1080:40*512+1082] = b'\x53\xef'
    for valid in (True, False):
        if not valid:
            payload[528] ^= 1
        encoder = zlib.compressobj(wbits=-12)
        stream = encoder.compress(payload) + encoder.flush()
        assert len(stream) < 512
        fixture = img.copy()
        struct.pack_into('>Q', fixture, 2*c, (1 << 62) | (3*c+7))
        fixture[3*c+7:3*c+7+len(stream)] = stream
        src.write_bytes(fixture)
        disk('import', 'ubuntu' if valid else 'invalid', src, ok=valid)
    disk('use', 'ubuntu')
    if len(sys.argv) == 2:
        subprocess.run([sys.argv[1], root / 'disks/ubuntu'], check=True)
        # A separate XBOOTLDR with an Ubuntu-style relative symlink.
        tree = root / 'boot'
        tree.mkdir()
        (tree / 'initrd.img-1').write_bytes(b'original-initrd')
        (tree / 'initrd.img').symlink_to('initrd.img-1')
        part = root / 'boot.ext4'
        subprocess.run(['mke2fs', '-q', '-t', 'ext4', '-d', tree, str(part), '8M'], check=True)
        full = bytearray(10 * 1024 * 1024)
        full[:c] = payload
        full[1152:1168] = bytes.fromhex('ffc213bce6596242a352b275fd6f7172')
        struct.pack_into('<QQ', full, 1184, 2048, 18431)
        struct.pack_into('<Q', full, 544, 20479)
        struct.pack_into('<Q', full, 560, 20446)
        struct.pack_into('<I', full, 600, zlib.crc32(full[1024:17408]))
        struct.pack_into('<I', full, 528, 0)
        struct.pack_into('<I', full, 528, zlib.crc32(full[512:604]))
        full[16*c:144*c] = part.read_bytes()
        fixture = img[:3*c] + full
        struct.pack_into('>Q', fixture, 24, len(full))
        for i in range(len(full)//c):
            struct.pack_into('>Q', fixture, 2*c+i*8, (i+3)*c)
        src.write_bytes(fixture)
        disk('import', 'cloud', src)
        subprocess.run([sys.argv[1], root / 'disks/cloud', 'original-initrd'], check=True)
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
