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
            assert b'\x1b[2J\x1b[0;30;48;5;153m' in data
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
    # A GPU-only edit must trigger the same save/discard flow. Cursor on
    # memory persists, wrap from the top to the GPU setting.
    cfg = root / 'vms/demo/config'
    old_profile = cfg.read_text()
    assert old_profile.startswith('hosted-v1 ')
    step(enter, '硬件与启动')
    step(down * 2 + enter, '启用 GPU 加速')
    step(b'\x1b[A' * 4 + enter, '允许可信客体')
    step(enter, '启用 GPU 加速')  # default cancel
    step(enter, '允许可信客体')
    step(b'\x1b[D\r', '关闭 GPU 加速')
    step(esc, '保存配置更改')
    step(enter, '使用宿主 GPU')
    assert cfg.read_text().startswith('hosted-v2 768 1 kgsl\n')
    step(esc, '退出 Hosted')
    step(enter, '使用宿主 GPU')
    step(down * 2 + enter, '关闭 GPU 加速')
    step(down + enter, '启用 VDRM 显示、输入')
    step(b'\x1b[D\r', '关闭 VDRM 显示与输入')
    step(esc, '保存配置更改')
    step(enter, '硬件与启动')
    assert cfg.read_text().startswith('hosted-v3 768 1 kgsl vdrm\n')
    hint = root / 'vms/.uclamp-demo'

    def vm_show():
        return subprocess.check_output([exe, 'vm', 'show', 'demo'], cwd=root / 'machine',
                                       text=True, timeout=3)

    assert 'uclamp.min=' not in vm_show()
    for bad in (b'0', b'1025', b'42\x00', b'-5', b'12345', b'42\n0', b' 30'):
        hint.write_bytes(bad)
        assert 'uclamp.min=' not in vm_show()
    hint.unlink()
    other = root / 'vms/.uclamp-other'
    other.write_text('420\n')
    hint.symlink_to(other)
    assert 'uclamp.min=' not in vm_show()
    hint.unlink()
    hint.write_text('1024\n')
    hint.chmod(0o600)
    assert 'uclamp.min=1024' in vm_show()
    hint.write_text('420\n')
    assert 'uclamp.min=420' in vm_show()
    hint.chmod(0o666)
    assert 'uclamp.min=' not in vm_show()
    hint.chmod(0o600)
    step(esc, '退出 Hosted')
    step(enter, '显示  VDRM')
    step(down * 2 + enter, '关闭 VDRM 显示与输入')
    step(b'\x1b[A', '关闭 GPU 加速')
    print('PASS VDRM save and reload')
    step(enter, '启用 GPU 加速')
    step(esc, '保存配置更改')
    step(enter, '硬件与启动')
    assert cfg.read_text() == old_profile
    assert 'uclamp.min=' not in vm_show()
    print('PASS per-VM VDRM scheduling hint, validation and non-VDRM fallback')
    step(esc, '退出 Hosted')
    print('PASS per-VM KGSL opt-in, cancel, save, reload and disable')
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
    subprocess.run([exe, 'vm', 'delete', 'demo', 'confirm'], cwd=root / 'machine', check=True)
    assert not hint.exists() and other.read_text() == '420\n'
