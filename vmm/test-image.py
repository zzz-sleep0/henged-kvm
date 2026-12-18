# SPDX-License-Identifier: GPL-2.0-only
import fcntl
import tarfile
import os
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
    def legacy(payload):
        n = len(payload)//c
        img = bytearray(5*c)
        struct.pack_into('>IIQIIQIIQQI', img, 0, 0x514649fb, 3, 0, 0, 16,
                         len(payload), 0, 1, c, 2*c, 1)
        struct.pack_into('>II', img, 96, 4, 104)
        struct.pack_into('>Q', img, c, (1<<63) | (4*c))
        struct.pack_into('>Q', img, 2*c, 3*c)
        for i in range(n+5):
            img[3*c+2*i+1] = 1
        for i in range(n):
            struct.pack_into('>Q', img, 4*c+i*8, (1<<63) | ((5+i)*c))
        return img + payload

    img = legacy(data + bytes(c))
    src.write_bytes(img)
    disk('import', 'arch', src, ok=False)
    copy = root / 'disks/arch'
    assert not copy.exists()
    copy.write_bytes(img)
    disk('use', 'arch')
    disk('list')
    import zlib
    payload = bytearray(c)
    payload[1024:1040] = bytes.fromhex('af3dc60f838472478e793d69d8477de4')
    struct.pack_into('<QQ', payload, 1056, 40, 210)
    struct.pack_into('<8sIIIIQQQQ16sQIII', payload, 512, b'EFI PART', 65536,
                     92, 0, 0, 1, 255, 34, 222, bytes(16), 2, 128, 128,
                     zlib.crc32(payload[1024:17408]))
    struct.pack_into('<I', payload, 528, zlib.crc32(payload[512:604]))
    payload[40*512+1080:40*512+1082] = b'\x53\xef'
    (root / 'disks/ubuntu').write_bytes(legacy(payload + bytes(c)))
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
        (root / 'disks/cloud').write_bytes(legacy(full))
        subprocess.run([sys.argv[1], root / 'disks/cloud', 'original-initrd'], check=True)
    with (machine / 'pid').open('r') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        disk('default', ok=False)
    disk('default')
    with copy.open('r+b') as f:
        f.seek(c)
        f.write(bytes(8))
    disk('use', 'arch', ok=False)
    archive = root / 'root fs.tar.xz'
    tree = root / 'tree'
    tree.mkdir()
    (tree / 'item').write_bytes(b'hello')
    (tree / 'item').chmod(0o751)
    os.link(tree / 'item', tree / 'other')
    (tree / 'soft').symlink_to('item')
    tree.chmod(0o755)
    with tarfile.open(archive, 'w:xz') as f:
        def root_mode(member):
            if member.name == '.':
                member.mode = 0o555
            return member
        f.add(tree, arcname='.', filter=root_mode)
    with archive.open('rb') as locked:
        fcntl.flock(locked, fcntl.LOCK_EX)
        disk('rootfs', 'busy', archive, '64', ok=False)
        assert not (root / 'disks/busy').exists()
    disk('rootfs', 'os', archive, '63', ok=False)
    disk('rootfs', 'os', archive, '64')
    disk('rootfs', 'os', archive, '64', ok=False)
    ext = root / 'disks/os'
    assert ext.stat().st_size == 64 << 20 and ext.stat().st_blocks * 512 < 64 << 20
    squash = root / 'base.squashfs'
    subprocess.run(['mksquashfs', tree, squash, '-quiet', '-no-progress', '-comp', 'xz'], check=True)
    disk('import', 'squash', squash)
    disk('use', 'squash')
    def vm(*args, ok=True):
        r = subprocess.run([exe, 'vm', *args], cwd=machine, capture_output=True, text=True)
        assert (r.returncode == 0) == ok, (args, r)
        return r.stdout
    vm('create', 'readonly')
    vm('create', '../oops', ok=False)
    disk('use', 'os')
    vm('create', 'writable')
    assert '只读' in vm('show', 'readonly') and '原盘写入' in vm('show', 'writable')
    assert 'writable' in vm('list')
    disk('default')
    disk('delete', 'os', 'confirm', ok=False)
    vm('delete', 'writable', 'confirm')
    assert ext.exists()
    (root / 'disks/old').write_bytes(legacy(ext.read_bytes()))
    for i, source in enumerate(['os', ext, squash, 'old']):
        target = root / f'export{i}.tar'
        disk('export', source, target)
        disk('export', source, target, ok=False)
        with tarfile.open(target) as f:
            assert f.getmember('.').mode == (0o755 if source == squash else 0o555)
            assert f.extractfile('./item').read() == b'hello'
            assert f.getmember('./item').mode == 0o751
            assert f.getmember('./soft').linkname == 'item'
            assert any(m.islnk() for m in f)
    # mke2fs creates a root-owned lost+found even for unprivileged callers.
    disk('rootfs', 'again', root / 'export0.tar', '64', ok=os.geteuid() == 0)
    disk('rootfs', 'from-squash', root / 'export2.tar', '64')
    bad = root / 'unsafe.tar'
    with tarfile.open(bad,'w') as f:
        f.addfile(tarfile.TarInfo('../escape'))
    disk('rootfs', 'unsafe', bad, '64', ok=False)
    assert not (root / 'disks/escape').exists() and not (root / 'disks/unsafe').exists()
print('PASS raw import, legacy reads, ext4/SquashFS rootfs round trips, locks and rejection')
