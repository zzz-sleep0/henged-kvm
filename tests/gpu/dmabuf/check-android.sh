#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run only from a private, verified test bundle and only with the VM stopped.
set -eu
umask 077
cd "$(dirname "$0")"
fail() { echo "$*" >&2; exit 1; }
case "$#" in
	0) surface=0 ;;
	1) [ "$1" = --surface ] || fail "unknown option"; surface=1 ;;
	*) fail "usage: sh check-android.sh [--surface]" ;;
esac
[ "$(id -u)" = 0 ] || fail "root required"
[ "$(stat -c '%u:%a' .)" = '0:700' ] || fail "private root directory required"
exec 8>>test.lock
flock -n 8 8>&8 || fail "test already running"
sha256sum -c SHA256SUMS >/dev/null
cd machine
sha256sum -c SHA256SUMS >/dev/null
if [ "$surface" = 1 ]; then
	[ "$(getprop ro.build.version.sdk)" -ge 36 ] || fail "surface requires API 36+"
	for asset in libhosted_surface.so HostedSurface.dex; do
		awk -v f="$asset" '$2==f {found=1} END {exit !found}' SHA256SUMS ||
			fail "missing verified $asset"
	done
fi
[ -c /dev/kgsl-3d0 ] || fail "KGSL unavailable"
ctl=/data/adb/modules/hosted_linux/ctl.sh
ko=/sys/module/hosted_guest
restore=0
loaded=0
finish() {
	result=$?
	trap - EXIT
	trap '' INT TERM HUP
	if [ "$loaded" = 1 ]; then
		state=$(./hosted status) || fail "cannot determine VM state"
		if ! echo "$state" | grep -qw vm=empty; then
			echo "$state" | grep -qw state=done || fail "test backend busy; no forced unload"
			./hosted release || fail "release failed"
			./hosted status | grep -qw vm=empty || fail "VM still held"
		fi
		rmmod hosted_guest || fail "test KO still busy"
	fi
	if [ "$restore" = 1 ]; then
		sh "$ctl" load >/dev/null && sh "$ctl" owned || fail "original KO restore failed"
		echo "RESTORED original KO"
	fi
	exit "$result"
}
if [ -d "$ko" ]; then
	[ -f "$ctl" ] && sh "$ctl" owned || fail "unknown owner of running KO"
	./hosted status | grep -qw vm=empty || fail "VM in use"
	[ "$(cat "$ko/refcnt")" = 0 ] || fail "KO has references"
fi
if ! ./owner probe >preflight.log 2>&1 ||
   ! grep -q '^--dmabuf-fd requires foreground run with --gpu kgsl$' preflight.log ||
   ! grep -q '^AHB-PROBE-PASS' preflight.log; then
	tail -16 preflight.log
	fail "AHB preflight"
fi
trap finish EXIT
trap 'exit 130' INT TERM HUP
if [ -d "$ko" ]; then
	sh "$ctl" unload
	restore=1
fi
insmod ./hosted_guest.ko
loaded=1
for i in $(seq 1 60); do
	[ ! -c /dev/hkvm ] || break
	sleep 0.1
done
[ -c /dev/hkvm ] || fail "missing hkvm device"
check_retired() {
	awk '/^kgsl: imports=/ {
		split($4, s, "=")
		split($5, r, "=")
		ok = s[2] > 0 && s[2] == r[2]
	} END {exit !ok}' "$1.log" || fail "$1 GPU retirement"
}
test_run() {
	label=$1
	shift
	echo "RUN $label"
	if ! "$@" </dev/null >"$label.console" 2>"$label.log"; then
		tail -28 "$label.console" | cut -c1-180
		tail -16 "$label.log" | cut -c1-180
		fail "$label failed"
	fi
	check_gpu
	if grep -Ei 'DEVICE_LOST|submit failed|GPU fault|HBUF fail|Kernel panic|Oops:|no dma-heap|VK_KHR_external_memory_fd would be unavailable' "$label.console"; then
		tail -20 "$label.console" | cut -c1-180
		fail "$label driver or Guest failure"
	fi
	if [ "$label" != off ]; then check_retired "$label"; fi
	grep -E '^(HBUF|AHB-CROSS|AHB-EGL|AHB-DISPLAY|AHB-WINDOW|AHB-SURFACE|AHB Android)' "$label.console" || true
	grep -E '^(dmabuf:|guest-dmabuf:|kgsl: imports=|scanout:)' "$label.log" || true
	if ! ./hosted status | grep -qw vm=empty; then
		./hosted release
		./hosted status | grep -qw vm=empty || fail "VM still held"
	fi
}
since=$(set -o pipefail; dmesg | awk -F'[][]' '$2 ~ /^[ 0-9]+[.][0-9]+$/ {stamp=$2} END {print stamp}')
[ -n "$since" ] || fail "no monotonic kernel timestamps"
# Android's KGSL may report a command processor error even when the driver
# returned a valid fence and the pixels matched. Retain only GPU diagnostics.
check_gpu() {
	(
		set -o pipefail
		dmesg | awk -F'[][]' -v since="$since" '
			($2 + 0) > (since + 0) && tolower($0) ~ /kgsl|adreno|gpu fault|gmu fault/ {print}
		' >pool.gpu.log
	) || fail "cannot check host GPU diagnostics"
	if grep -Ei 'bus error|fault|timeout|hang detected|device lost' pool.gpu.log; then
		fail "host GPU diagnostic during test"
	fi
}
for mode in off kgsl; do
	test_run "$mode" ./hosted run --firmware input --disk ../rootfs.squashfs \
		--initrd none --memory 1024 --cpus 8 --gpu "$mode"
done
grep -q '^HBUF-HEAP-PASS' off.console && grep -q '^HBUF OFF' off.console &&
	grep -q '^HBUF KGSL-ONLY' kgsl.console &&
	grep -q '^HBUF-PRIME-PASS engine=fd slots=6 gbm-create=1 atomic=5 fences=ok identity=preserved' kgsl.console &&
	grep -q '^HBUF-PRIME-PASS engine=zink slots=6 gbm-create=1 atomic=5 fences=ok identity=preserved' kgsl.console &&
	grep -q '^HBUF-LOCAL-PASS engine=fd slots=6 checked=5529600' kgsl.console &&
	grep -q '^HBUF-LOCAL-PASS engine=zink slots=6 checked=5529600' kgsl.console &&
	awk '/^guest-dmabuf: / {
		split($2, i, "=")
		split($3, r, "=")
		ok = i[2] >= 12 && i[2] == r[2]
	} END {exit !ok}' kgsl.log || fail "Guest system heap or opt-in"
test_run pool ./owner reset
[ "$(grep -c '^HBUF-LIFETIME-PASS' pool.console)" = 1 ] &&
	grep -q '^kgsl: session=1 reclaimed_contexts=0 reclaimed_bos=1$' pool.log &&
	grep -q '^kgsl: session=2 reclaimed_contexts=0 reclaimed_bos=1$' pool.log &&
	grep -q '^HBUF-PRIME-PASS engine=fd slots=6 proxy-attach=rejected' pool.console &&
	grep -q '^HBUF-PRIME-PASS engine=zink slots=6 proxy-attach=rejected' pool.console &&
	grep -q '^HBUF-GBM-PASS engine=fd slots=6 identity=preserved' pool.console &&
	grep -q '^HBUF-GBM-PASS engine=zink slots=6 identity=preserved' pool.console &&
	grep -q '^HBUF-DRAW-COMPLETE engine=fd ' pool.console &&
	grep -q '^HBUF-DRAW-COMPLETE engine=zink ' pool.console &&
	grep -q '^HBUF COMPLETE' pool.console &&
	grep -q '^AHB-EGL-PASS slots=6 checked=5529600' pool.console &&
	grep -q '^AHB-CROSS-KERNEL-PASS slots=6 checked=5529600' pool.console &&
	awk '/^dmabuf: slots=6 / {
		split($3, i, "=")
		split($4, r, "=")
		ok = i[2] >= 18 && i[2] == r[2] && $5 == "boots=2"
	} END {exit !ok}' pool.log || fail "incomplete DMA-BUF run"
echo "PASS Guest DMA-BUF and Android pixel verification"
test_run display ./owner display
grep -q '^HBUF-LEASE-PASS fd=held fb=held reuse=ok' display.console || fail "scanout lease lifetime"
grep -Eq '^HBUF-DISPLAY-PASS frames=12 slots=3 atomic=11 overlaps=[1-9][0-9]* identity=preserved' display.console &&
	grep -q '^HBUF DISPLAY' display.console &&
	grep -q '^AHB-DISPLAY-PASS frames=12 held_ms=80 fences=12 checked=22118400' display.console &&
	grep -q '^scanout: latched=12 retired=12 fences=12 ignored=0 broken=0$' display.log ||
	fail "incomplete fixed-pool scanout"
echo "PASS three-buffer scanout, delayed release and overlap"
test_run window ./owner window
grep -q '^HBUF-WINDOW-PASS swaps=60 events=59' window.console &&
	grep -q '^HBUF WINDOW' window.console &&
	grep -Eq '^AHB-WINDOW-PASS swaps=60 used=[23] nonsequential=[0-9]+ samples=240' window.console &&
	grep -q '^scanout: latched=60 retired=60 fences=60 ignored=0 broken=0$' window.log ||
	fail "incomplete EGL GBM window run"
echo "PASS EGL swap, GBM front buffers and DRM page-flip events"
if [ "$surface" = 1 ]; then
	test_run surface ./owner surface
	grep -Eq '^HBUF-DISPLAY-PASS frames=12 slots=3 atomic=11 overlaps=[1-9][0-9]* identity=preserved' surface.console &&
		grep -q '^HBUF DISPLAY' surface.console &&
		grep -q '^AHB-SURFACE-PASS frames=12 slots=3' surface.console &&
		grep -Eq '^scanout: latched=12 retired=12 fences=[0-9]+ ignored=0 broken=0$' surface.log ||
		fail "incomplete SurfaceFlinger scanout"
	echo "PASS SurfaceFlinger page flips and releases"
fi
