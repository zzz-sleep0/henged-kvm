"""Exercise init's console branches with real BusyBox ash and simulated mounts."""
import os
from pathlib import Path
import pty
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BUSYBOX = ROOT / 'initramfs/hosted/busybox'


def simulate(script, early, late, backup):
    # No controlling terminal in a new session: /dev/tty exists but open fails.
    before, after = script.split('/bin/busybox mount -t devtmpfs devtmpfs /dev')
    text = before.replace('/dev/console', early) + after.replace('/dev/console', late)
    text = text.replace('/dev/hvc0', backup)
    text = text.replace('exec /bin/busybox reboot -f', 'exit 43')
    text = text.replace('exec /bin/sh',
                        '[ -t 0 ] && [ -t 1 ] && [ -t 2 ] && exit 42; exit 44')
    lines = ['exec 0<&- 1>&- 2>&-']
    for line in text.splitlines():
        if line.startswith(('/bin/busybox mount ', '/bin/busybox --install ',
                            '[ -c ')) and '/bin/busybox ' in line:
            continue
        lines.append(line)
    command = '\n'.join(lines)
    if '/bin/busybox' in command or 'reboot' in command or 'exec /bin/' in command:
        raise ValueError('Unexpected init command, review test substitutions')
    return subprocess.run([BUSYBOX, 'sh', '-c', command], start_new_session=True,
                          timeout=3).returncode


def markers(master):
    output = bytearray()
    while True:
        try:
            output.extend(os.read(master, 4096))
        except BlockingIOError:
            break
    return tuple(line.decode() for line in output.splitlines()
                 if line.startswith(b'hosted guest initramfs '))


def main():
    original = subprocess.check_output(['git', 'show', '6f545cd:initramfs/init'],
                                       cwd=ROOT, text=True)
    current = (ROOT / 'initramfs/init').read_text()
    current = current.replace("/hosted/busybox ln -s hosted /bin || exit 1", "")
    # This test simulates the console fallback without touching real disks.
    prefix, disk = current.split("ROOTDEV=/dev/vda\n", 1)
    current = prefix + "if [ ! -t 0 ]; then" + disk.split("if [ ! -t 0 ]; then", 1)[1]
    current = current.replace("$(/bin/busybox cat /sys/devices/system/cpu/online)", "0")
    master, slave = pty.openpty()
    try:
        os.set_blocking(master, False)
        ok, fail = os.ttyname(slave), '/dev/tty'
        early_msg = 'hosted guest initramfs shell running'
        ready = 'hosted guest initramfs ready'
        # 1: ash exited, 42: shell with three TTYs, 43: no-console branch.
        cases = [
            ('primary', ok, ok, fail, (42, 42), (early_msg, ready)),
            ('late primary', fail, ok, fail, (1, 42), (ready,)),
            ('backup', fail, fail, ok, (1, 42), (ready,)),
            ('no console', fail, fail, fail, (1, 43), ()),
            ('non-terminal', '/dev/null', '/dev/null', ok, (43, 42), (ready,)),
            # Opening the primary PTY acquires it as the session's controlling
            # terminal, so /dev/tty is then usable for both scripts.
            ('early acquires tty', ok, fail, fail, (42, 42), (early_msg, ready)),
        ]
        for name, early, late, backup, expected, messages in cases:
            for index, script in enumerate((original, current)):
                code = simulate(script, early, late, backup)
                actual = markers(master)
                wanted = messages if index or early == ok else ()
                print(name, ('original', 'patched')[index], code, actual)
                if (code, actual) != (expected[index], wanted):
                    raise AssertionError((name, code, actual, expected[index], wanted))
    finally:
        os.close(master)
        os.close(slave)


if __name__ == '__main__':
    main()
