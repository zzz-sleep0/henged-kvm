#!/bin/sh
# Run as root on the matching Android device, with no other VM running.
set -eu
umask 077
base=$(cd "$(dirname "$0")" && pwd)
machine=${1:-/data/local/tmp/hl/machine}
disk=${2:-$base/ns.squashfs}
disk=$(realpath "$disk")
test -f "$disk"
cd "$machine"
S=/sys/devices/hosted_guest
test "$(id -u)" = 0
test "$(uname -r)" = "$(cat kernel)"
test ! -d /sys/module/hosted_guest
log=$(mktemp -d "$base/result.XXXXXX")
echo "Guest log directory $log"
grep -E '  (input|hosted_guest.ko|hosted)$' checksums >"$log/checksums"
test "$(wc -l <"$log/checksums")" -eq 3
sha256sum -c "$log/checksums"
step() {
    printf '%s' "$1" >"$S/control"
    op=$(echo "$1" | tr ' ' '-')
    for i in $(seq 1 100); do
        st=$(cat "$S/status")
        case "$st" in
            *"state=done op=$op rc=0 "*) return 0 ;;
            *"state=done op=$op "*) break ;;
        esac
        sleep 0.15
    done
    echo "$st" >&2
    return 1
}
cleanup() {
    for i in $(seq 1 120); do
        st=$(cat "$S/status") || exit 1
        case "$st" in
            *state=idle\ *|*state=done\ *|*state=uploading\ *)
                if rmmod hosted_guest 2>/dev/null; then
                    echo 'Module unloaded'
                    return
                fi ;;
            *state=queued\ *|*state=running\ *) printf stop >"$S/control" || : ;;
        esac
        sleep 0.1
    done
    echo "Backend still busy. $st" >&2
    exit 1
}
insmod ./hosted_guest.ko ram_mib=512
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
step check
step run
step 'irq run'
cat input >"$S/upload"
step stage
step populate
step 'linux run'
./hosted machine "$disk" </dev/null >"$log/console" 2>"$log/status" &
pid=$!
for i in $(seq 1 150); do
    grep -qE '^NS (PASS|FAIL)' "$log/console" && break
    kill -0 "$pid" 2>/dev/null || break
    sleep 0.2
done
tail -13 "$log/console"
./hosted stop
for i in $(seq 1 100); do
    kill -0 "$pid" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$pid" 2>/dev/null; then exit 1; fi
wait "$pid"
grep -q 'exit_reason=stopped ' "$log/status"
test "$(grep -c '^NS inner pid=1 child=2 reaped=42' "$log/console")" -eq 16
grep -q '^NS PASS user pid mnt uts ipc net time cgroup' "$log/console"
! grep -q '^NS FAIL' "$log/console"
