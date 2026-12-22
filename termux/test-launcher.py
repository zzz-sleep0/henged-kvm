# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the Termux wrapper without su or access to Android storage."""
from pathlib import Path
import shutil
import subprocess
import tempfile

launcher = Path(__file__).with_name('hosted').read_text()
payload = '/data/data/com.termux/files/usr/lib/hosted'
assert launcher.count(payload) == 1
bash = shutil.which('bash')
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / 'launcher').write_text(launcher.replace(payload, '"$PWD"'))
    (root / 'setup.sh').write_text('# END OF SETUP\n')
    (root / 'cat').symlink_to(shutil.which('cat'))
    (root / 'su').write_text('#!/bin/sh\n[ "$#" = 2 ] && [ "$1" = -c ] && printf %s "$2"\n')
    (root / 'su').chmod(0o700)
    (root / 'hosted').write_text(
        '#!/bin/sh\nprintf "%s\\0" "${HOSTED_FOREGROUND_SCHED-unset}" '
        '"${HOSTED_FOREGROUND_UCLAMP-unset}" "$@"\n')
    (root / 'hosted').chmod(0o700)

    def command(env, *args):
        script = subprocess.check_output(
            [bash, 'launcher', *args], cwd=root, env={'PATH': tmp, **env}, text=True)
        # Never run the root setup. Simulate su clearing the entire environment.
        return script.split('# END OF SETUP\n')[1]

    args = ['vm', 'start', "Arch ' test", '']
    for mode, minimum in [(None, None), ('off', None), (None, '420'), ('auto', '1024'),
                          ('', '0'), ("a'b", "'; echo unexpected; #"), ('on', '$(echo test)\n')]:
        env = {'HOSTED_UNRELATED': 'must-not-be-forwarded'}
        if mode is not None:
            env['HOSTED_FOREGROUND_SCHED'] = mode
        if minimum is not None:
            env['HOSTED_FOREGROUND_UCLAMP'] = minimum
        script = command(env, *args)
        assert 'must-not-be-forwarded' not in script
        out = subprocess.check_output(['/bin/sh', '-c', script], cwd=root, env={})
        expected = [s if s is not None else 'unset' for s in (mode, minimum)]
        assert out == ('\0'.join(expected + args) + '\0').encode(), out
    assert not command(env, 'update', 'hosted')
print('PASS Termux scheduling options, quoting, clean environment and component updates')
