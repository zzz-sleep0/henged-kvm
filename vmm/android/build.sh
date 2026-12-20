#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Use the Android SDK javac/d8 tools and an NDK with API 36.
set -euo pipefail
cd "$(dirname "$0")"
out=${1:?pass an absolute output directory}
[[ $out == /* ]]
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
jar=${ANDROID_JAR:-${ANDROID_HOME:?}/platforms/android-35/android.jar}
names=(Broker)
if [[ ${2:-} != embedded ]]; then names+=(Viewer); fi
for name in "${names[@]}"; do
    mkdir -p "$tmp/$name"
    javac -source 8 -target 8 -classpath "$jar" -d "$tmp/$name" "$name.java"
    d8 --min-api 34 --lib "$jar" --output "$tmp/$name" "$tmp/$name"/org/hosted/linux/*.class
    cp "$tmp/$name/classes.dex" "$out/${name,,}.dex"
done
cc=( "${ANDROID_CC:-aarch64-linux-android36-clang}" -std=gnu11 -O2 -Wl,-z,defs,-z,max-page-size=16384 )
"${cc[@]}" gralloc.c -landroid -o "$out/gralloc"
"${cc[@]}" -fPIC -shared broker.c surface.c -landroid -o "$out/libhosted_broker.so"
[[ ${2:-} != embedded ]] || exit 0
"${cc[@]}" -fPIC -shared -DVIEWER_DEX="\"$out/viewer.dex\"" vdrm-view.c -o "$out/libvdrm_consumer.so"
