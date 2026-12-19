#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Reject kernel configurations unsupported by the EL1 hosted loader."""
import pathlib
import sys

config = {}
for line in pathlib.Path(sys.argv[1]).read_text().splitlines():
    if line.startswith("CONFIG_") and "=" in line:
        key, value = line.split("=", 1)
        config[key] = value
    elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
        config[line[2:-11]] = "n"

required = {
    "CONFIG_HOSTED": "y",
    "CONFIG_PRINTK": "y",
    # Native virtual terminals for distribution gettys, with hvc0 as the console.
    "CONFIG_VT": "y",
    "CONFIG_DUMMY_CONSOLE": "y",
    "CONFIG_VT_CONSOLE": "n",
    "CONFIG_HVC_HOSTED": "y",
    "CONFIG_DEVTMPFS": "y",
    # Hosted DMA-BUF proxies and native completion fences live in the Guest.
    "CONFIG_DMA_SHARED_BUFFER": "y",
    "CONFIG_SYNC_FILE": "y",
    "CONFIG_DRM": "y",
    "CONFIG_DRM_VKMS": "y",
    "CONFIG_DMABUF_HEAPS": "y",
    "CONFIG_DMABUF_HEAPS_SYSTEM": "y",
    "CONFIG_VIRTIO_HOSTED": "y",
    "CONFIG_VIRTIO_BLK": "y",
    "CONFIG_VIRTIO_NET": "y",
    "CONFIG_NETDEVICES": "y",
    "CONFIG_PACKET": "y",
    "CONFIG_INET": "y",
    "CONFIG_SECURITY": "y",
    "CONFIG_SECURITY_LANDLOCK": "y",
    "CONFIG_SECCOMP_FILTER": "y",
    "CONFIG_KVM": "n",
    "CONFIG_CPU_IDLE": "n",
    "CONFIG_ARM64_CNP": "n",
    "CONFIG_UNMAP_KERNEL_AT_EL0": "n",
    # These paths save, restore or replace VBAR behind the loader's back.
    "CONFIG_ARM_SDE_INTERFACE": "n",
    "CONFIG_MITIGATE_SPECTRE_BRANCH_HISTORY": "n",
    "CONFIG_SUSPEND": "n",
    "CONFIG_HIBERNATION": "n",
    "CONFIG_CPU_PM": "n",
    "CONFIG_ARM64_MTE": "n",
    "CONFIG_ARM64_SVE": "n",
    "CONFIG_ARM64_SME": "n",
    "CONFIG_ARM64_PSEUDO_NMI": "n",
    "CONFIG_SOFTIRQ_ON_OWN_STACK": "n",
    "CONFIG_TICK_ONESHOT": "y",
    "CONFIG_HZ_PERIODIC": "y",
    "CONFIG_NO_HZ_COMMON": "n",
    "CONFIG_EXPERT": "y",
    "CONFIG_ARM64_4K_PAGES": "y",
    "CONFIG_ARM64_VA_BITS": "39",
    "CONFIG_PGTABLE_LEVELS": "3",
    "CONFIG_ARM64_PA_BITS": "48",
    "CONFIG_RELOCATABLE": "n",
    "CONFIG_RANDOMIZE_BASE": "n",
    "CONFIG_ARM64_PTR_AUTH": "n",
    "CONFIG_ARM64_PTR_AUTH_KERNEL": "n",
    "CONFIG_ARM64_BTI": "n",
    "CONFIG_ARM64_BTI_KERNEL": "n",
    "CONFIG_SHADOW_CALL_STACK": "n",
    "CONFIG_UNWIND_PATCH_PAC_INTO_SCS": "n",
    "CONFIG_KASAN": "n",
    "CONFIG_LTO_NONE": "y",
}
# Keep the shared guest usable across supported Android KMIs.
for feature in """
    UNIX98_PTYS UNIX SYSVIPC POSIX_MQUEUE USER_NS PID_NS IPC_NS UTS_NS NET_NS
    TIME_NS CGROUPS MEMCG CGROUP_PIDS CFS_BANDWIDTH PSI TASKSTATS TASK_XACCT
    TASK_IO_ACCOUNTING TASK_DELAY_ACCT VM_EVENT_COUNTERS IKCONFIG_PROC
    BINFMT_MISC KEYS SECURITYFS CROSS_MEMORY_ATTACH INOTIFY_USER FANOTIFY
    FUSE_FS CONFIGFS_FS OVERLAY_FS TMPFS_XATTR EXT4_FS_POSIX_ACL BLK_DEV_LOOP
    SQUASHFS_XZ SQUASHFS_ZLIB SQUASHFS_LZ4 SQUASHFS_LZO SQUASHFS_ZSTD
    SWAP ZRAM ZRAM_BACKEND_LZ4 ZRAM_BACKEND_ZSTD
    IPV6 TUN VETH BRIDGE VLAN_8021Q UNIX_DIAG IP_MULTICAST IP_MULTIPLE_TABLES
    IPV6_MULTIPLE_TABLES NF_TABLES_INET NF_CONNTRACK NF_NAT NFT_CT NFT_NAT
    NFT_MASQ NFT_REDIR NFT_REJECT NFT_LIMIT NFT_LOG
""".split():
    required["CONFIG_" + feature] = "y"

errors = []
if "landlock" not in config.get("CONFIG_LSM", "").strip('"').split(","):
    errors.append("CONFIG_LSM must include landlock")
for key, expected in required.items():
    # Kconfig removes invisible dependent booleans from .config altogether.
    actual = config.get(key, "n")
    print(f"{key}={actual} (required {expected})")
    if actual != expected:
        errors.append(key)
if errors:
    sys.exit("Unsupported hosted configuration: " + ", ".join(errors))
