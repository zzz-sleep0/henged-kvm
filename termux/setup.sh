# SPDX-License-Identifier: GPL-2.0-only
# Executed by Android sh in the root-owned runtime directory.
case "$(uname -r)" in
    6.1.*-android14-*) kmi=android14-6.1 ;;
    6.6.*-android15-*) kmi=android15-6.6 ;;
    *) echo "Unsupported host KMI: $(uname -r)" >&2; exit 1 ;;
esac
if [ "$component" = first ] && [ -x ./hosted ]; then
    [ "$(cat kernel)" = "$kmi" ] || { echo 'Run hosted update ko' >&2; exit 1; }
else
    [ "$component" != first ] || component=all
    [ "$component" = all ] || [ -x ./hosted ] || { echo 'Run hosted update' >&2; exit 1; }
    (
        flock -n 9 || { echo 'Hosted is busy' >&2; exit 1; }
        flock -n 8 || { echo 'Stop the VM first' >&2; exit 1; }
        payload=/data/data/com.termux/files/usr/lib/hosted
        tmp=$(mktemp -d .install.XXXXXXXX)
        trap 'rm -rf "$tmp"' EXIT
        stage() {
            cp "$payload/$1" "$tmp/$2"
            chmod "$3" "$tmp/$2"
            echo "$4  $tmp/$2" | sha256sum -c - >/dev/null
        }
        # STAGE
        if [ -f "$tmp/hosted_guest.ko" ]; then echo "$kmi" >"$tmp/kernel"; fi
        for f in input hosted_guest.ko kernel hosted; do
            if [ -f "$tmp/$f" ]; then mv -f "$tmp/$f" "./$f"; fi
        done
    ) 9>>../lock 8>>pid
fi
