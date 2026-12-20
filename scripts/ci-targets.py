#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Choose standalone builds from paths in the complete push."""
import sys

jobs = set()
for raw in sys.stdin:
    path = raw.rstrip()
    if path.endswith('.md'):
        continue
    if path.startswith(('vmm/', 'guest/gbm/', 'tests/', 'abi/hosted-display.h')):
        jobs.add('vmm')
    elif path.startswith(('loader/ko-hosted/', 'tools/test-ko-', 'tools/check-ko', 'scripts/build-ddk')):
        jobs.add('ko')
    elif path.startswith(('abi/hosted-uapi.', 'abi/hosted-io.', 'abi/hosted-pool.')):
        jobs.update(('ko', 'vmm'))
    elif path.startswith(('module/', 'scripts/test-module.sh', 'scripts/package-module.py')):
        jobs.add('package')
    elif path.startswith(('abi/', 'patches/', 'config/', 'initramfs/', 'scripts/', 'tools/', 'module/', '.github/')):
        jobs = {'full'}
        break
if 'package' in jobs and len(jobs) > 1:
    jobs = {'full'}
for job in sorted(jobs):
    print(f'{job}=yes')
