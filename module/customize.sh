# SPDX-License-Identifier: GPL-2.0-only
SKIPUNZIP=1
[ "$(uname -m)" = aarch64 ] || abort "需要 ARM64"
case "$(uname -r)-" in
  6.1.[0-9]*-android14-*) kmi=android14-6.1 ;;
  6.6.[0-9]*-android15-*) kmi=android15-6.6 ;;
  *) abort "不支持的宿主内核 $(uname -r)" ;;
esac
[ ! -d /sys/module/hosted_guest ] || abort "请先关闭客体并卸载 hosted_guest"
ui_print "- Hosted Linux · $kmi"
unzip -o "$ZIPFILE" module.prop service.sh ctl.sh uninstall.sh 'common/*' "bin/$kmi/*" -d "$MODPATH" >&2 || abort "解包失败"
mv "$MODPATH/common" "$MODPATH/machine" || abort "安装失败"
mv "$MODPATH/bin/$kmi/"* "$MODPATH/machine/" || abort "安装失败"
(cd "$MODPATH/machine" && sha256sum -c SHA256SUMS) || abort "校验失败"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/machine/hosted" 0 0 0700
set_perm "$MODPATH/ctl.sh" 0 0 0700
set_perm "$MODPATH/service.sh" 0 0 0700
set_perm "$MODPATH/uninstall.sh" 0 0 0700
ui_print "- 安装不会加载 KO。重启后在 root 终端运行 /data/adb/modules/hosted_linux/machine/hosted。"
