#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
umask 077
fail() { echo "$*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || fail "需要 root"
mod=$(cd "$(dirname "$0")" && pwd -P)
data=/data/adb/hosted
ko=/sys/module/hosted_guest
mkdir -p "$data/machine"
chmod 700 "$data" "$data/machine"
cd "$data/machine"
exec 9>../lock
flock -n 9 9>&9 || fail "有操作正在进行"
for f in hosted input kernel hosted_guest.ko SHA256SUMS; do
    [ -L "$f" ] || ln -s "$mod/machine/$f" "$f"
    [ "$(readlink "$f")" = "$mod/machine/$f" ] || fail "安装路径不一致"
done
kmi=$(cat kernel)
case "$(uname -r)-:$kmi" in
    6.1.[0-9]*-android14-*:android14-6.1|6.6.[0-9]*-android15-*:android15-6.6) ;;
    *) fail "宿主 KMI 已变更，请重新安装" ;;
esac
fingerprint="$(uname -r) $(sha256sum SHA256SUMS)"
matches() { [ -f "../$1" ] && [ "$(cat "../$1")" = "$fingerprint" ]; }
record() { printf '%s\n' "$fingerprint" > "../$1.tmp"; mv "../$1.tmp" "../$1"; }
approved() { matches manual && matches autoload; }
identity() {
    [ -d "$ko" ] && [ -c /dev/hkvm ] || return 1
    printf '%s %s %s' "$fingerprint" "$(cat /proc/sys/kernel/random/boot_id)" "$(stat -c %i "$ko")"
}
owned() { [ -f ../owner ] && [ -d "$ko" ] && [ -c /dev/hkvm ] && [ "$(cat ../owner)" = "$(identity)" ]; }
require_owner() { owned || fail "请先在本模块中手动加载 KO"; }
idle() {
    exec 7>>pid
    flock -n 7 7>&7 || fail "请先正常关闭客体"
}
verify() { sha256sum -c SHA256SUMS >/dev/null || fail "运行包校验失败"; }
case "${1:-}" in
  status)
    echo "KMI $kmi"
    if owned; then echo "KO 已加载"; ./hosted status
    elif [ -d "$ko" ]; then echo "KO 由其他实例加载"
    else echo "KO 未加载"; fi
    if approved; then echo "开机加载 已开启"; else echo "开机加载 已关闭"; fi
    if matches manual; then echo "手动验证 已通过"; fi
    for f in ../rootfs.squashfs ../rootfs.ext4 ../rootfs.ext4.bak; do
        if [ -f "$f" ]; then ls -lh "$f"; fi
    done
    if [ -f ../config ]; then cat ../config; fi ;;
  load|boot)
    if [ "$1" = boot ]; then approved || fail "未授权当前内核与运行包"; fi
    [ ! -d "$ko" ] && [ ! -e /dev/hkvm ] || fail "已有模块加载"
    verify
    insmod ./hosted_guest.ko
    i=0
    while [ ! -c /dev/hkvm ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i+1)); done
    if [ ! -c /dev/hkvm ] || ! ./hosted status; then
        rm -f ../autoload
        rmmod hosted_guest || true
        fail "设备验证失败"
    fi
    identity >../owner
    if [ "$1" = load ]; then
        if ! matches manual; then rm -f ../autoload; fi
        record manual
    fi ;;
  enable) require_owner; matches manual || fail "请先手动加载"; record autoload ;;
  disable) rm -f ../autoload ;;
  unload) require_owner; idle; rmmod hosted_guest; rm -f ../owner ;;
  import)
    idle
    case "$2" in
        squashfs) magic=68737173; offset=0; count=4 ;;
        ext4) magic=53ef; offset=1080; count=2 ;;
        *) fail "未知镜像格式" ;;
    esac
    dst=../rootfs.$2
    [ ! -e "$dst" ] || fail "已有镜像，拒绝覆盖"
    src=/sdcard/Download/rootfs.$2
    [ -f "$src" ] || fail "请先放入 $src"
    trap 'rm -f ../import.tmp' EXIT
    cp "$src" ../import.tmp
    chmod 600 ../import.tmp
    actual=$(od -An -tx1 -j "$offset" -N "$count" ../import.tmp | tr -d ' \n')
    [ "$actual" = "$magic" ] || fail "镜像格式不符"
    if [ "$2" = squashfs ]; then
        sha256sum ../import.tmp | sed 's|  ../import.tmp$|  ../rootfs.squashfs|' > disk.sha256
    fi
    mv ../import.tmp "$dst" ;;
  config)
    [ "$#" = 6 ] || fail "参数数量不符"
    case "$2" in [1-8]) ;; *) fail "CPU 数量应为 1–8" ;; esac
    case "$3" in ''|*[!0-9]*) fail "内存格式错误" ;; esac
    [ "$3" -ge 160 ] && [ "$3" -le 4096 ] || fail "内存范围 160–4096 MiB"
    case "$4" in *[!0-9,]*) fail "绑核格式错误" ;; esac
    case "$5" in *[!0-9.]*) fail "DNS 格式错误" ;; esac
    case "$6" in ext4|squashfs) ;; *) fail "磁盘类型错误" ;; esac
    printf 'config %s %s %s %s %s\n' "$2" "$3" "${4:--}" "${5:--}" "$6" > ../config.tmp
    mv ../config.tmp ../config ;;
  owned|start)
    require_owner
    verify
    if [ -s disk.sha256 ]; then
        cat SHA256SUMS disk.sha256 > checksums.tmp
        mv checksums.tmp checksums
    fi
    [ "$1" != owned ] || exit 0
    if [ -f ../config ]; then read -r key cpus ram pins dns disk < ../config
    else cpus=1; ram=512; pins=-; dns=-; disk=squashfs; fi
    set -- start-loaded --cpus "$cpus" --memory "$ram"
    if [ "$pins" != - ]; then set -- "$@" --pin "$pins"; fi
    if [ "$dns" != - ]; then set -- "$@" --dns "$dns"; fi
    if [ "$disk" = ext4 ]; then
        [ -s ../rootfs.ext4 ] || fail "请先导入 ext4"
        touch persistent
    else
        [ -s disk.sha256 ] || fail "请先导入 rootfs.squashfs"
        rm -f persistent
    fi
    ./hosted "$@" 9>&- ;;
  grow)
    case "$2" in ''|*[!0-9]*) fail "请输入整数 GiB" ;; esac
    printf '%s\n1\n' "$2" | ./hosted disk-grow ;;
  backup|restore|delete)
    case "$1" in backup) n=1 ;; restore) n=2 ;; delete) n=3 ;; esac
    printf '%s\n1\n' "$n" | ./hosted disk-backup ;;
  release) require_owner; idle; ./hosted release ;;
  send) require_owner; printf '%s\n' "$2" | ./hosted send ;;
  console) tail -c 12288 console ;;
  logs) tail -c 8192 vmm.log ;;
  bootlog) tail -c 4096 ../boot.log ;;
  *) fail "未知操作" ;;
esac
