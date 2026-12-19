#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Assemble throwaway test media from *trusted* ARM64 drivers on glibc Linux.
# Does not fetch, mount, modify or redistribute a user's filesystem.
set -euo pipefail
umask 077
if [[ $# != 3 || $(uname -m) != aarch64 ]]; then
	echo "usage on ARM64: $0 MESA_LIBDIR TURNIP_SO NEW_DIRECTORY" >&2
	exit 2
fi
src=$(cd "$(dirname "$0")" && pwd)
mesa=$(realpath -e "$1")
turnip=$(realpath -e "$2")
mkdir -- "$3"
cd "$3"
tree=$(mktemp -d .tree.XXXXXXXX)
trap 'rm -rf -- "$tree"' EXIT
mkdir "$tree"/{bin,sbin,proc,sys,dev,tmp,etc,hgpu}
install -m755 "$src/../../initramfs/hosted/busybox" "$tree/bin/"
ln -s busybox "$tree/bin/sh"
install -m755 "$src/init" "$tree/sbin/"
lib=$tree/hgpu
install -m755 "$src"/{compute,draw,info,session} "$lib/"
install -m644 "$src/vector.spv" "$lib/"
install -m755 "$turnip" "$lib/libvulkan_freedreno.so"
install -m755 /lib/ld-linux-aarch64.so.1 "$lib/"
install -m755 "$mesa"/{libEGL_mesa.so.0,dri/kgsl_dri.so,dri/zink_dri.so,libgallium-*.so} "$lib/"
# Dynamic dependencies of the ICD and DRI driver are not needed by the loader
# itself. Resolve those too. Use the host's ldd only on trusted binaries.
LD_LIBRARY_PATH="$mesa" ldd "$lib"/{compute,draw,session,info,*.so,*.so.0} >dependencies.txt
if grep 'not found' dependencies.txt; then exit 1; fi
while read -r dep; do
	install -m755 "$dep" "$lib/"
done < <(awk '/=> \// {print $3}' dependencies.txt | sort -u)
echo '{"file_format_version":"1.0.1","ICD":{"api_version":"1.4.0","library_path":"/hgpu/libvulkan_freedreno.so"}}' > "$lib/icd.json"
echo '{"file_format_version":"1.0.0","ICD":{"library_path":"libEGL_mesa.so.0"}}' > "$lib/50_mesa.json"
(cd "$lib" && sha256sum * > ../etc/driver.sha256)
mksquashfs "$tree" rootfs.squashfs -all-root -noappend -no-progress -processors 2 -comp gzip
# A separate writable disk lets PID 1 remember a single reboot. The normal
# demo requires only the read-only SquashFS image.
if [[ ${REBOOT_DISK:-0} == 1 ]]; then
	size=$(( $(du -sm "$tree" | cut -f1) + 96 ))
	mkfs.ext4 -q -F -L gpu-smoke -d "$tree" rootfs.ext4 "${size}M"
	e2fsck -fn rootfs.ext4
fi
sha256sum rootfs.* > SHA256SUMS
