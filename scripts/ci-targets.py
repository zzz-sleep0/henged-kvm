#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Select the guest-kernel build from paths in a complete push.

The normal push path deliberately leaves userspace, KO and packaging work to
local builds or an explicit workflow_dispatch target. Guest kernel changes
are the only automatic build because they need the ARM64 runner.
"""
import sys

guest_abi = {
    'abi/hosted-abi.h',
    'abi/hosted-memory.h',
    'abi/hosted-gpu.h',
    'abi/hosted-gpu-ring.h',
    'abi/hosted-drm.h',
    'abi/hosted-dmabuf.h',
    'abi/kgsl-native.h',
    'abi/kgsl-info.h',
}

guest = False
for raw in sys.stdin:
    path = raw.rstrip()
    if path.endswith('.md'):
        continue
    if path.startswith(('patches/', 'config/', 'initramfs/')) or path in guest_abi:
        guest = True
if guest:
    print('guest=yes')
