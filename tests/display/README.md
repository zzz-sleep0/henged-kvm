# Hosted VKMS smoke test

Run only with a disposable Guest. This replaces PID 1 and powers the Guest
off after testing. Never attach a persistent disk. PID 1 tries to mount
/dev/vda as ext4 read-write and exports the second frame only when it finds
a /.hkdisplay-test marker. Use a new empty directory for each run.

```sh
DRM_PREFIX=/path/to/arm64-sysroot/usr sh tests/display/build.sh scanout.cpio
mkdir root
touch root/.hkdisplay-test
truncate -s 64M scratch.ext4
mkfs.ext4 -d root scratch.ext4
```

With the matching CI module loaded, put both files in its machine directory.
Run `./hosted start-loaded --gpu off --disk scratch.ext4 --writable --memory 1024 --cpus 4 --initrd scanout.cpio`.
Wait for shutdown. Expect two SCANOUT lines and HKDISPLAY PASS in console.
Copy the scratch disk back and use the dimensions printed by SCANOUT.

```sh
debugfs -R 'dump /scanout.xrgb result.xrgb' scratch.ext4
python3 tests/display/check.py result.xrgb 1280 720
```

The second privileged DRM client uses GETFB2 on the active CRTC. This only
tests linear dumb buffers on a single primary plane. The scratch disk is a
test fixture, never a runtime display transport. No Wayland, cursor plane,
hardware rendering or Android presentation is tested here.
