#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the interactive manager with the test-only ioctl adapter and a PTY."""
import fcntl
import hashlib
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import termios
import time

binary = Path(sys.argv[1]).resolve()
network = sys.argv[2] == '1'
os.environ.update(TEST_RELEASE='6.1.157-android14-11-test', TERM='dumb')
command = [binary, '--device', 'device', 'menu']
running = ('state=running op=linux-boot rc=-115 hosted_uapi=1 seq=17 vm=ready '
           'vcpu=running cpus=2 pin=1,0 ram_mib=640 calls=135 running_mask=0x3\n')


def script(keys):
    r = subprocess.run(command, input=keys, capture_output=True, text=True, timeout=5)
    assert r.returncode == 0 and '已退出菜单' in r.stdout, r
    return r.stdout + r.stderr


def wait_for(fd, token):
    deadline = time.monotonic() + 4
    data = b''
    while token.encode() not in data:
        assert select.select([fd], [], [], max(0, deadline - time.monotonic()))[0], data[-600:]
        chunk = os.read(fd, 4096)
        assert chunk, data[-600:]
        data += chunk
    return data.decode()


def terminal(keys, control):
    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    try:
        with subprocess.Popen([binary], stdin=slave, stdout=slave, stderr=slave) as p:
            os.write(master, b'0\n')
            assert 'Hosted Linux' in wait_for(master, '已退出菜单')
            assert p.wait(timeout=3) == 0
        p = subprocess.Popen(command, stdin=slave, stdout=slave, stderr=slave)
        try:
            def enter(line, expect='选择 › '):
                os.write(master, (line + '\n').encode())
                return wait_for(master, expect)

            assert 'PID ' in wait_for(master, '选择 › ')
            enter('4')
            assert '退出菜单' in enter('0')
            enter('2', 'guest> ')
            assert not termios.tcgetattr(slave)[3] & (termios.ICANON | termios.ECHO)
            os.write(master, b'x\r')
            assert select.select([keys], [], [], 2)[0] and keys.read(128) == b'x\r'
            with open('console', 'ab') as f:
                f.write(b'guest-only echo\n')
            wait_for(master, 'guest-only echo')
            assert '已离开串口' in enter('.exit')
            assert termios.tcgetattr(slave) == original
            assert not select.select([keys], [], [], 0.05)[0]
            enter('8')
            enter('2', '1 确认')
            Path('status').write_text(running.replace('seq=17', 'seq=18'))
            assert 'VM state changed' in enter('1', '按回车返回')
            assert not select.select([control], [], [], 0.05)[0]
            enter('')
            enter('0', '已退出菜单')
            assert p.wait(timeout=3) == 0 and termios.tcgetattr(slave) == original
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
    finally:
        os.close(master)
        os.close(slave)


with tempfile.TemporaryDirectory() as t:
    root = Path(t)
    machine = root / 'machine'
    machine.mkdir()
    os.chdir(machine)
    Path('device').touch()
    Path('status').write_text(running)
    custom = root / 'custom disk.img'
    custom.write_bytes(bytes(4096))
    boot = f'4\n9\n1\n{custom}\n4\n8\n2\n{custom}\n4\n8\n6\n{custom}\n4\n8\n7\nroot=/dev/vda1 rw\n'
    preview = script(boot + '0\n').rsplit('Hosted Linux', 1)[1]
    assert f'{custom} · 只读' in preview and f'内核  {custom}' in preview
    assert f'启动  {custom}' in preview and '参数  root=/dev/vda1 rw' in preview
    assert '原盘写入' not in script(f'4\n9\n2\n{custom}\n0\n0\n')
    assert f'{custom} · 原盘写入' in script(f'4\n9\n2\n{custom}\n1\n0\n')
    assert '要求磁盘 initramfs' in script('4\n8\n4\n0\n')
    assert '启动  内置 /init' in script('4\n8\n5\n0\n')
    assert '普通文件绝对路径' in script('4\n8\n6\nrelative\n0\n')
    reset = script(boot + '9\n2\n0\n').rsplit('Hosted Linux', 1)[1]
    assert str(custom) not in reset and 'root=/dev/vda1' not in reset
    print('PASS Linux boot menu, custom paths, write confirmation and reset')
    for name in ('control', 'keys'):
        os.mkfifo(name)
    with open('control', 'r+b', buffering=0) as control, open('keys', 'r+b', buffering=0) as keys:
        result = script('8\n3\n1\n0\n')
        assert '其他实例占用后端' in result and not select.select([control], [], [], 0)[0]
        with open('pid', 'w') as lock:
            lock.write(f'{os.getpid()}\n')
            lock.flush()
            fcntl.flock(lock, fcntl.LOCK_EX)
            assert '当前  vCPU 2' in script('8\n2\n0\n8\n3\n')
            assert not select.select([control], [], [], 0)[0]
            script('8\n2\n1\n8\n3\n1\n0\n')
            assert select.select([control], [], [], 1)[0]
            assert control.read(512) == b'v1 17 reset\nv1 17 stop\n'
            script('6\n中文 test\n6\n' + 'a' * 513 + '\n0\n')
            assert select.select([keys], [], [], 1)[0]
            assert keys.read(1024) == '中文 test\r'.encode()
            Path('console').write_bytes(b'\x1b[6n\x1b]0;old-title\a\nhello\nguest> ')
            Path('vmm.log').write_text('VirtIO completed blk=42\n')
            output = script('5\n1\n5\n2\n5\n3\n0\n')
            assert 'hello' in output and 'blk=42' in output and 'seq=17' in output
            assert '\x1b' not in output and 'old-title' not in output
            terminal(keys, control)
        Path('status').write_text(running.replace('state=running', 'state=done'))
        script('9\n5\n1\n0\n')
        assert select.select([control], [], [], 1)[0] and control.read(128) == b'v1 17 release\n'
        Path('status').write_text('partial')
        assert '状态不可用' in script('8\n3\n0\n')
        assert not select.select([control], [], [], 0)[0]
    print('PASS interactive PTY, console return, log view, ownership, confirmation and stale controls')

    Path('status').write_text(running)
    output = script('3\n1\n1\n3\n3\n768\n3\n2\n0\n3\n2\n0,0\n3\n1\n9\n3\n3\n159\n3\n3\n2049\n0\n')
    assert '下次  1 vCPU  ·  768 MiB' in output and '不重复' in output
    assert output.count('超出范围') == 3 and '下次  1 vCPU  ·  768 MiB' in output.rsplit('Hosted Linux', 1)[1]
    if Path('/sys/devices/system/cpu/cpu1').exists():
        for value in ('1 0', '1,0', '1，0', '1, 0'):
            assert '下次  2 vCPU  ·  512 MiB\n绑核  1,0' in script('3\n2\n'+value+'\n0\n')
    ext4 = root / 'rootfs.ext4'
    assert '需要已有' in script('4\n2\n0\n') and not ext4.exists()
    ext4.symlink_to(machine / 'status')
    assert '需要已有' in script('4\n2\n0\n')
    ext4.unlink()
    ext4.write_bytes(b'Z'*512)
    assert '正常关机' in script('4\n5\n0\n')
    ext4.unlink()
    Path('status').write_text(running.replace('state=running', 'state=done'))
    assert '需要已有' in script('4\n5\n0\n')
    ext4.write_bytes(b'Z'*512)
    assert '只支持扩容' in script('4\n5\n-1\n0\n')
    assert '保留原盘备份' in script('4\n5\n2\n0\n0\n')
    assert ext4.read_bytes() == b'Z'*512 and not list(root.glob('rootfs.ext4.*'))
    assert '暂无备份' in script('4\n6\n0\n0\n')
    if os.geteuid() == 0:
        backup = root / 'rootfs.ext4.bak'
        data = b'A'*4096 + bytes(1024*1024) + b'B'*512
        ext4.write_bytes(data)
        assert '已备份' in script('4\n6\n1\n1\n0\n')
        assert backup.read_bytes() == data and backup.stat().st_blocks < 2048
        ext4.write_bytes(b'Z'*512)
        with backup.open('rb') as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            assert '被占用' in script('4\n6\n1\n1\n0\n')
        assert backup.read_bytes() == data
        assert '已备份' in script('4\n6\n1\n1\n0\n')
        script('4\n6\n3\n0\n0\n')
        assert backup.read_bytes() == b'Z'*512
        assert '已删除' in script('4\n6\n3\n1\n0\n') and not backup.exists()
        print('PASS sparse backup, lock exclusion, rotation and confirmed deletion')
    Path('status').write_text(running)
    assert 'ext4 持久写入' in script('4\n2\n0\n')
    assert not Path('persistent').exists()
    Path('persistent').touch()
    Path('net.dns').write_text('1.1.1.1\n')
    output = script('4\n1\n4\n3\n8.8.8.8\n4\n3\nbad\n4\n4\n9\n2\n0\n') if network else script('4\n1\n9\n2\n0\n')
    assert 'SquashFS 临时写入' in output and 'ext4 持久写入' in output.rsplit('Hosted Linux', 1)[1]
    assert ext4.read_bytes() == b'Z'*512 and Path('persistent').exists()
    assert Path('net.dns').read_text() == '1.1.1.1\n'
    if network:
        assert 'DNS 8.8.8.8' in output and 'IPv4 地址无效' in output and '网络  关闭' in output
        Path('net.dns').write_text('bad\n')
        assert 'net.dns 无效' in script('4\n4\n0\n')
    else:
        assert '未编译网络支持' in output
    print('PASS session-only CPU, affinity, memory, disk, DNS and input bounds')

    package = {'hosted': b'vmm', 'input': b'firmware', 'hosted_guest.ko': b'ko',
               'kernel': b'android14-6.1\n'}
    (root / 'rootfs.squashfs').write_bytes(b'root')
    for name, data in package.items():
        Path(name).write_bytes(data)
    def row(name, data):
        return f'{hashlib.sha256(data).hexdigest()}  {name}\n'
    sums = ''.join(row(k, v) for k, v in package.items())
    Path('SHA256SUMS').write_text(sums)
    checks = Path('checksums')
    script('7\n0\n0\n')
    assert not checks.exists()
    Path('input').write_bytes(b'changed')
    assert 'Checksum mismatch' in script('7\n1\n0\n') and not checks.exists()
    Path('input').write_bytes(package['input'])
    assert '校验通过' in script('7\n1\n0\n')
    expected = sums + row('../rootfs.squashfs', b'root')
    assert checks.read_text() == expected and checks.stat().st_mode & 0o077 == 0
    (root / 'rootfs.squashfs').write_bytes(b'changed')
    assert 'Checksum mismatch' in script('7\n0\n') and checks.read_text() == expected
    assert not list(machine.glob('.checksums-*'))
    assert 'Expected' not in script('9\n1\n0\n')
    print('PASS confirmed first-use setup, bad firmware rejection and unchanged existing manifest')
    os.chdir(root.parent)
