# Android 显示池实验

适用于可信的 Hosted ARM64 Guest。需要配套 KO、CI Guest 固件、Guest 中的 hosted_gbm.so 和 KGSL Mesa、使用本目录 JNI 库的 VDRM Consumer。已在 Arch Linux ARM、KWin 6.8.4 和 Android API 37 上测试。实验包不包含 APK、发行版镜像或固件，不能直接用作升级包。

## 构建

在仓库根目录使用带对应 API 的 Android NDK 和 ARM64 Linux 静态构建环境。以下为 NDK 命令示例。默认构建不嵌入 Gralloc。

```sh
# 将 javac、d8 和 NDK 的 clang 加入 PATH，设置 ANDROID_HOME
vmm/android/build.sh /tmp/hosted-display
make -C vmm GRALLOC=/tmp/hosted-display/gralloc SLIRP=1 LDFLAGS=-static hosted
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

VMM 内嵌 gralloc、broker.dex 和 libhosted_broker.so。只需要给实验用 VDRM Consumer 替换 libvdrm_consumer.so。保留原文件以便回滚。这个 JNI 版本只负责画面，未实现输入和音频。

VMM 启动的 app_process 持有事务、真实释放回调和显示池引用。App 只传 SurfaceView 的父图层。静止画面可以重接，杀掉 App 不会释放正在使用的帧。显示进程本身故障或同步栅栏失败仍会停止 VM。此实验只验证了当前设备的双 FD 句柄布局，依赖 Android 框架的 ActivityThread 引导接口。

Guest 的普通 DMA-BUF 不能直接扫描输出。KWin 尝试直接导入时可能记录 EXDEV，随后通过 GPU 合成到 Hosted 池。大批次 KGSL 提交依赖 0053 及配套 KO 和 VMM。

诊断版构建增加 SCANOUT_TEST=1。仅在合成测试图下设置 HOSTED_SCANOUT_CAPTURE 为新文件路径，可用以下命令检查各帧的颜色、顺序和释放前一致性。正常版不读回像素。

    tests/gpu/dmabuf/build-wayland.sh /tmp/wayland-test
    # 在 Guest 的 Wayland 会话中运行 wayland-test 240 30
    python3 tests/gpu/dmabuf/check-wayland.py vmm.log guest.console --capture scan.gz --edges

默认严格比对 RGB。--edges 仅允许与当前图像相邻像素方向一致的单级取整。
