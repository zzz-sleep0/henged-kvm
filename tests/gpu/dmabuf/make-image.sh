#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run only on a trusted ARM64 glibc build host with compatible driver binaries.
set -euo pipefail
umask 077
if [[ $# != 3 || $(uname -m) != aarch64 ]]; then
	echo "usage: $0 MESA_LIBDIR TURNIP_SO NEW_DIRECTORY" >&2
	exit 2
fi
src=$(cd "$(dirname "$0")" && pwd)
mesa=$(realpath -e "$1")
turnip=$(realpath -e "$2")
runtime=$(realpath -e "${HBUF_RUNTIME_LIBDIR:-$(dirname "$(realpath /lib/ld-linux-aarch64.so.1)")}")
mkdir -- "$3"
cd "$3"
tree=$(mktemp -d .tree.XXXXXXXX)
trap 'rm -rf -- "$tree"' EXIT
mkdir "$tree"/{bin,sbin,proc,sys,dev,tmp,etc,hgpu}
install -m755 "$src/../../../initramfs/hosted/busybox" "$tree/bin/"
ln -s busybox "$tree/bin/sh"
install -m755 "$src/init" "$tree/sbin/"
lib=$tree/hgpu
install -m755 "$src/../dmabuf-test" "$src/../../../guest/gbm/hosted_gbm.so" "$lib/"
install -m755 "$turnip" "$lib/libvulkan_freedreno.so"
install -m755 "$runtime/ld-linux-aarch64.so.1" "$lib/"
install -m755 "$mesa"/{libEGL_mesa.so.0,gbm/dri_gbm.so,dri/kgsl_dri.so,dri/zink_dri.so,libgallium-*.so} "$lib/"
# Zink opens the Vulkan loader dynamically.
install -m755 "$runtime/libvulkan.so.1" "$lib/"
# Inspect DT_NEEDED recursively. Use the supplied distribution's loader and
# libraries as a unit without running its binaries on the build host.
export LC_ALL=C
queue=("$lib"/*)
for ((i = 0; i < ${#queue[@]}; i++)); do
	elf=${queue[i]}
	readelf -d "$elf" >"$tree/.needed"
	while read -r soname; do
		[[ $soname != */* && $soname != .* ]]
		if [[ -f "$lib/$soname" ]]; then continue; fi
		dep="$runtime/$soname"
		if [[ -f "$mesa/$soname" ]]; then dep="$mesa/$soname"; fi
		install -m755 "$dep" "$lib/$soname"
		queue+=("$lib/$soname")
	done < <(sed -n 's/.*(NEEDED).*\[\([^]]*\)\].*/\1/p' "$tree/.needed")
done
rm "$tree/.needed"
echo '{"file_format_version":"1.0.0","ICD":{"library_path":"libEGL_mesa.so.0"}}' > "$lib/50_mesa.json"
echo '{"file_format_version":"1.0.1","ICD":{"api_version":"1.4.0","library_path":"/hgpu/libvulkan_freedreno.so"}}' > "$lib/icd.json"
(cd "$lib" && sha256sum * > ../etc/driver.sha256)
mksquashfs "$tree" rootfs.squashfs -all-root -noappend -no-progress -processors 2 -comp gzip -Xcompression-level 1
sha256sum rootfs.squashfs > SHA256SUMS
