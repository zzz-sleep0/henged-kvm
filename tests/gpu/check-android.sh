#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# One disposable test in a private directory. The VMM owns the temporary KO.
set -eu
umask 077
fail() { echo "$*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || fail "需要 root"
cd "$(dirname "$0")"
case "$(stat -c '%u:%a' .)" in 0:700) ;; *) fail "请使用 root 私有目录，权限 0700" ;; esac
exec 8>>test.lock
flock -n 8 8>&8 || fail "测试正在运行"
[ -f rootfs.squashfs ] && [ ! -L rootfs.squashfs ] || fail "测试盘不存在"
sha256sum -c SHA256SUMS >/dev/null || fail "测试盘校验失败"
cd machine
sha256sum -c SHA256SUMS >/dev/null || fail "运行包校验失败"
[ -c /dev/kgsl-3d0 ] || fail "宿主没有 KGSL"
ctl=/data/adb/modules/hosted_linux/ctl.sh
ko=/sys/module/hosted_guest
restore=0
idle() { (exec 9>>pid; flock -n 9 9>&9); }
finish() {
	rc=$?
	trap - EXIT
	trap '' INT HUP TERM
	for i in $(seq 1 90); do
		if idle && [ ! -d "$ko" ]; then break; fi
		sleep 1
	done
	if ! idle || [ -d "$ko" ]; then
		fail "实验实例仍占用后端，请查看 machine/vmm.log，未强制卸载。"
	fi
	if [ "$restore" = 1 ]; then
		sh "$ctl" load >/dev/null && sh "$ctl" owned || fail "原模块恢复失败"
		echo "已恢复原模块"
	fi
	exit "$rc"
}
idle || fail "实验目录已有虚拟机运行"
if [ -d "$ko" ]; then
	[ -f "$ctl" ] && sh "$ctl" owned || fail "已加载的 KO 不属于 Hosted 模块"
	./hosted status | grep -qw vm=empty || fail "请先正常关闭客体"
fi
trap finish EXIT
trap 'exit 130' INT HUP TERM
if [ -d "$ko" ]; then
	sh "$ctl" unload
	restore=1
fi
echo "测试只读镜像 · 8 vCPU · KGSL · 结束后自动关机"
./hosted start --gpu kgsl --memory 1024 --cpus 8 --initrd none --disk ../rootfs.squashfs
for i in $(seq 1 75); do
	idle && break
	sleep 1
done
idle || fail "测试未按时结束"
grep -E 'HGPU|GLES:|GLES-DRAW|Vulkan:|VULKAN-COMPUTE|KGSL-SESSION' console || true
grep '^kgsl: imports=' vmm.log || true
grep -q '^HGPU PASS' console && grep -q '^VULKAN-COMPUTE-PASS' console &&
	[ "$(grep -c '^GLES-DRAW-PASS' console)" = 2 ] &&
	awk '/^kgsl: imports=/ {
		split($4, s, "=")
		split($5, r, "=")
		ok = s[2] > 0 && s[2] == r[2]
	} END {exit !ok}' vmm.log || fail "测试失败，请查看 machine/console 和 machine/vmm.log"
