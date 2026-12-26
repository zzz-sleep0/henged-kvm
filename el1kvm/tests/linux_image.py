# SPDX-License-Identifier: GPL-2.0
"""Build the ARM64 EFI guest with its root on the second virtio-blk partition."""
import os
from pathlib import Path
import shutil
import struct
import sys

sys.dont_write_bytecode = True
from check import CLANG, KDIR, ROOT, run
from check_linux import kbuild, KSRC
from check_uefi import fat16, firmware, convert_disk, digest
from check_qemu import require

EFI = ROOT / "tests/uefi"


def build_linux(out):
    out = out.resolve()
    require(not any(c in str(p) for c in " ,:\n" for p in (out, KDIR, KSRC, EFI)),
            "unsupported build path")
    out.mkdir(parents=True, exist_ok=True)
    config = EFI / "linux.config"
    stamp = out / "sh-efi.config"
    require(not any(out.iterdir()) or stamp.is_file(), "use a dedicated empty EFI build directory")
    if (not stamp.is_file() or stamp.read_bytes() != config.read_bytes() or
            not (out / ".config").is_file()):
        stamp.write_bytes(config.read_bytes())
        kbuild(out, out, "allnoconfig", config=config)
    settings = (out / ".config").read_text().splitlines()
    for key in ("EFI_STUB", "ARM64_4K_PAGES", "ARM64_VA_BITS_39", "VIRTIO_BLK", "VIRTIO_MMIO",
                "EXT2_FS", "DEVTMPFS_MOUNT", "MSDOS_PARTITION"):
        require(f"CONFIG_{key}=y" in settings, f"missing Linux guest option {key}")
    require("CONFIG_BLK_DEV_INITRD=y" not in settings and 'CONFIG_LOCALVERSION="-sh-efi"' in settings,
            "expected an EFI kernel using only a disk root")
    print(f"Building Linux EFI Image in {out}", flush=True)
    kbuild(out, out, "Image", config=config)
    kernel = (out / "arch/arm64/boot/Image").read_bytes()
    require(kernel[:2] == b"MZ" and kernel[56:60] == b"ARM\x64", "invalid ARM64 EFI Linux Image")
    return kernel


def install_busybox(root, binary):
    """Copy a local static AArch64 executable into the guest, without running it on the host."""
    require(binary.is_file() and 64 <= binary.stat().st_size < 8 << 20, "invalid BusyBox file size")
    data = binary.read_bytes()
    require(data[:6] == b"\x7fELF\x02\x01" and struct.unpack_from("<H", data, 16)[0] in (2, 3) and
            struct.unpack_from("<H", data, 18)[0] == 183, "expected a little-endian AArch64 ELF")
    start, = struct.unpack_from("<Q", data, 32)
    size, count = struct.unpack_from("<HH", data, 54)
    require(size == 56 and count and start + count * size <= len(data), "invalid ELF program headers")
    types = {struct.unpack_from("<I", data, start + i * size)[0] for i in range(count)}
    require(1 in types and 3 not in types, "use a static BusyBox without an ELF interpreter")
    target = root / "bin/busybox"
    target.write_bytes(data)
    target.chmod(0o755)
    print(f"Guest BusyBox SHA-256 {digest(target)}", flush=True)
    for name in ("proc", "tmp"):
        (root / name).mkdir()
    shutil.copyfile(EFI / "busybox.sh", root / "etc/busybox.sh")


def root_volume(work, busybox=None):
    root = work / "root"
    root.mkdir()
    for name in ("dev", "sys", "etc", "bin", "sbin"):
        (root / name).mkdir()
    (root / "etc/issue").write_bytes(b"Sparse-Henge ext2 root\n")
    if busybox:
        install_busybox(root, busybox)
    init_flags = ["-DSH_BUSYBOX"] if busybox else []
    for name, flags in (("sbin/init", init_flags), ("bin/verify", ["-DSH_CHILD"])):
        run([CLANG, "--target=aarch64-linux-gnu", "-isystem", KDIR / "usr/include",
             "-ffreestanding", "-nostdlib", "-static", "-fno-builtin", "-fno-stack-protector",
             "-fuse-ld=lld", "-Wl,-e,_start", "-mgeneral-regs-only", "-Oz", "-Wall", "-Wextra",
             "-Werror", *flags, EFI / "init.c", "-o", root / name])
        (root / name).chmod(0o755)
    mkfs = shutil.which("mkfs.ext2")
    require(mkfs, "missing mkfs.ext2")
    image = work / "root.ext2"
    with image.open("xb") as f:
        f.truncate(8 << 20)
    env = os.environ.copy()
    env["E2FSPROGS_FAKE_TIME"] = "1798156800"
    run([mkfs, "-q", "-b", "4096", "-I", "256", "-m", "0", "-O", "none", "-L", "SHROOT",
         "-U", "18ada7c7-d432-49fa-b660-b7af026b874b", "-d", root, image], env=env)
    if shutil.which("e2fsck"):
        run(["e2fsck", "-fn", image])
    data = image.read_bytes()
    require(data[1080:1082] == b"\x53\xef" and b"Sparse-Henge Linux EFI boot OK" in data,
            "ext2 volume lacks the Linux init binary")
    return data


def linux_disk(kernel, root):
    """MBR with an EFI System Partition followed by a read-only Linux root."""
    esp = fat16(kernel)
    first = 2048
    second = first + len(esp) // 512
    struct.pack_into("<I", esp, 28, first)  # BPB_HiddSec
    table = bytearray(first * 512)
    table[510:512] = b"\x55\xaa"
    struct.pack_into("<I", table, 440, 0x53484b56)
    for i, (kind, start, size) in enumerate(((0xef, first, len(esp)), (0x83, second, len(root)))):
        struct.pack_into("<B3sB3sII", table, 446 + i * 16, 0, b"\xfe\xff\xff", kind,
                         b"\xfe\xff\xff", start, size // 512)
    return table + esp + root


def prepare_linux(work, qemu, out, busybox=None):
    kernel = build_linux(out)
    code, variables = firmware(qemu)
    disk = convert_disk(work, qemu, linux_disk(kernel, root_volume(work, busybox)))
    print(f"Built qcow2 with {len(kernel)} byte ARM64 Linux EFI Image on vda1 and ext2 on vda2")
    return (code, variables, disk), len(kernel)


if __name__ == "__main__":
    print(f"Built {len(build_linux(Path(sys.argv[1])))} bytes")
