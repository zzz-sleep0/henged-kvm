# SPDX-License-Identifier: GPL-2.0-only
import os, pty, sys, subprocess, select, tempfile, time, termios
from pathlib import Path
exe = Path('hosted').resolve()
with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    (root / 'machine').mkdir()
    (root / 'rootfs.squashfs').write_bytes(b'fake')
    master, slave = pty.openpty()
    old = termios.tcgetattr(slave)
    p = subprocess.Popen([exe, '--device', 'missing', 'menu'], stdin=slave, stdout=slave, stderr=slave, cwd=root / 'machine', env=dict(os.environ, TERM='xterm'))

    def step(keys, expect):
        if keys:
            os.write(master, keys)
        data = b''
        while expect.encode() not in data:
            assert select.select([master], [], [], 3)[0], data[-800:].decode(errors='replace')
            data += os.read(master, 65536)
        if expect in ('保存配置更改', '删除外部原文件'):
            assert b'\x1b[2J\x1b[0;30;48;5;157m' in data
            assert b'\x1b7' not in data and b'\x1b8' not in data
        time.sleep(0.06)
        while select.select([master], [], [], 0)[0]:
            os.read(master, 65536)
    down = b'\x1b[B'
    esc = b'\x1b'
    enter = b'\r'
    step(None, '退出 Hosted')
    step(enter, '新虚拟机名称')
    src=root.parent / (root.name+'.img')
    data=bytearray(65536)
    data[1080:1082]=b'\x53\xef'
    src.write_bytes(data)
    step(b'demo\r', '从文件导入')
    step(down+enter, 'ext4 磁盘镜像')
    step(down + enter, '源文件绝对路径')
    step(str(src).encode()+enter,'删除外部原文件')
    step(enter, '硬件与启动')
    assert src.exists() and (root/'disks/demo').read_bytes()==data
    src.unlink()
    step(down * 2 + enter, '内存容量')
    step(down * 2 + enter, 'MiB) › ')
    step(b'768\r', '内存容量')
    step(esc, '保存配置更改')
    step(b'\x1b[C', '保存配置更改')
    step(b'\x1b[D', '保存配置更改')
    step(enter, '硬件与启动')
    assert '768' in (root / 'vms/demo/config').read_text()
    step(enter, '内存容量')
    step(enter, 'MiB) › ')
    step(b'896\r', '内存容量')
    step(b'\x03', '保存配置更改')
    step(b'\x1b[C\r', '退出 Hosted')
    assert '768' in (root / 'vms/demo/config').read_text()
    step(b'\x1b[A\r', '1049l')
    assert p.wait(timeout=3) == 0
    assert old == termios.tcgetattr(slave)
    print('PASS fullscreen navigation and save')
    # A real rootfs import, with explicit consent to remove the input archive.
    import tarfile
    source = root.parent / (root.name + '.tar')
    with tarfile.open(source, 'w') as tar:
        tar.add(root / 'rootfs.squashfs', arcname='example')
    master, slave = pty.openpty()
    p = subprocess.Popen([exe, '--device', 'missing', 'menu'], stdin=slave,
                         stdout=slave, stderr=slave, cwd=root / 'machine',
                         env=dict(os.environ, TERM='xterm'))
    step(None,'退出 Hosted')
    step(down+enter,'新虚拟机名称')
    step(b'alpha\r','从文件导入')
    step(down+enter,'ext4 磁盘镜像')
    step(enter,'源文件绝对路径')
    step(str(source).encode()+enter,'磁盘容量')
    step(b'64\r','删除外部原文件')
    step(b'\033[D\r','硬件与启动')
    assert not source.exists() and (root/'disks/alpha').is_file()
    for name, timestamp in [('alpha', 10), ('demo', 20)]:
        marker = root / 'vms' / ('.boot-' + name)
        marker.touch()
        os.utime(marker, (timestamp, timestamp))
    (root/'vms/alpha/config').touch()
    step(esc, '退出 Hosted')
    step(enter, '768 MiB')
    step(esc, '退出 Hosted')
    step(b'\033[A\r','1049l')
    assert p.wait(timeout=3)==0
    print('PASS rootfs copy, confirmed removal and last-start order')
