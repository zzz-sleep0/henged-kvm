# SPDX-License-Identifier: GPL-2.0-only
import ctypes
import os
from pathlib import Path
import pty
import secrets
import select
import subprocess
import sys
import tarfile
import tempfile
import termios

exe = Path('hosted').resolve()
crypt = ctypes.CDLL('libcrypt.so.1').crypt
crypt.restype = ctypes.c_char_p
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    machine = root / 'machine'
    machine.mkdir()
    etc = root / 'etc'
    etc.mkdir()
    (etc / 'passwd').write_text('root:x:0:0::/root:/bin/sh\n')
    (etc / 'shadow').write_text('root:!:0:0:99999:7:::\n')
    (etc / 'group').write_text('root:x:0:\n')
    archive = root / 'test.tar'
    with tarfile.open(archive, 'w') as out:
        out.add(etc, arcname='etc')
    if len(sys.argv) > 1:
        archive = Path(sys.argv[1])
    for name in ('root', 'newuser', 'mismatch'):
        if name == 'newuser' and os.geteuid() != 0:
            continue  # chown of the new home requires root
        master, slave = pty.openpty()
        secret = secrets.token_hex(16).encode()

        def enter(prompt, value):
            data = b''
            while prompt.encode() not in data:
                assert select.select([master], [], [], 90)[0]
                data += os.read(master, 4096)
            assert secret not in data
            if value == secret:
                assert not termios.tcgetattr(slave)[3] & termios.ECHO
            os.write(master, value + b'\n')

        with subprocess.Popen([exe, 'disk', 'rootfs-account', name, archive, '1024'],
                              cwd=machine, stdin=slave, stdout=slave, stderr=slave) as proc:
            enter('用户名', name.encode())
            enter('新密码', secret)
            enter('再次输入', secret if name != 'mismatch' else b'')
            assert (proc.wait(timeout=60) == 0) == (name != 'mismatch')
            assert termios.tcgetattr(slave)[3] & termios.ECHO
        os.close(master)
        os.close(slave)
        image = root / 'disks' / name
        if name == 'mismatch':
            assert not image.exists()
            continue

        def read(path):
            return subprocess.check_output(['debugfs', '-R', 'cat /etc/' + path, image],
                                           stderr=subprocess.DEVNULL)

        hashed, = [line.split(b':')[1] for line in read('shadow').splitlines()
                   if line.startswith(name.encode() + b':')]
        assert hashed.startswith(b'$6$') and crypt(secret, hashed) == hashed
        if name == 'newuser':
            assert b'newuser:x:' in read('passwd') and b'newuser:x:' in read('group')
        subprocess.run(['e2fsck', '-fn', image], check=True, stdout=subprocess.DEVNULL)
        print('PASS', name, 'provisioning and filesystem check')
