# Android 显示池实验

适用于可信的 Hosted ARM64 Guest。需要配套 KO、CI Guest 固件、Guest 中的 hosted_gbm.so 和 KGSL Mesa、使用本目录 JNI 库的 VDRM Consumer。测试使用 Ubuntu ARM64 和 Weston。实验包不包含 APK、发行版镜像或固件，不能直接用作升级包。

## 构建

在仓库根目录使用带对应 API 的 Android NDK 和 ARM64 Linux 静态构建环境。以下为 NDK 命令示例。默认构建不嵌入 Gralloc。

```sh
aarch64-linux-android35-clang -std=gnu11 -O2 -Wl,-z,max-page-size=16384 vmm/android/gralloc.c -landroid -o /tmp/gralloc
make -C vmm clean
make -C vmm GRALLOC=/tmp/gralloc SLIRP=1 LDFLAGS=-static hosted
aarch64-linux-android36-clang -std=gnu11 -O2 -fPIC -shared -Wl,-z,defs,-z,max-page-size=16384 vmm/android/vdrm-view.c vmm/android/surface.c -landroid -o libvdrm_consumer.so
```

## 验证跨进程复用

在手机上以 root 进入可信且仅自身可写、可执行的 machine 目录。先加载匹配 KMI 的实验 KO，确认没有其他 VM。以下命令使用只读测试盘。请核对当前 Android 用户的 App UID。

```sh
set -e
uid=$(pm list packages -U com.vdrm.consumer | sed -n 's/^package:com\.vdrm\.consumer uid:\([0-9]*\)$/\1/p')
test -n "$uid"
./hosted prepare --firmware input --initrd none --memory 1024 --cpus 8 --gpu kgsl --append vkms.create_default_dev=0 --display-app "$uid" >prepare.log
seq=$(sed -n 's/.* seq=\([0-9]*\) .*/\1/p' prepare.log)
test -n "$seq"
./hosted run --disk ../rootfs.squashfs --gpu kgsl --display-app "$uid" --prepared-seq "$seq"
```

首次建池时 hosted 在当前目录临时解出 Bionic 分配程序，正常结束后删除。KO 持有三组 1280×720 BGRA8888 像素与元数据 DMA-BUF，行跨度 5120 字节。第二个进程按 VM 序号导出同一组对象。不要同时指定 --dmabuf-fd。VM release 回收池。

App 可在 Guest 运行后接入，当前帧可重播。已提交给 Android 的缓冲区仍须等待释放信号。强杀 App 导致未完成的释放无法确认时，VMM 会停止 VM。此实验只验证了当前设备的双 FD 句柄布局。
