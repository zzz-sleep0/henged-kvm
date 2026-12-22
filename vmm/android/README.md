# Android 显示池实验

适用于可信的 Hosted ARM64 Guest。需要配套 KO、CI Guest 固件、Guest 中的 hosted_gbm.so 和 KGSL Mesa、使用本目录 JNI 库的 VDRM Consumer。已在 Arch Linux ARM、KWin 6.8.4 和 Android API 37 上测试。实验包不包含 APK、发行版镜像或固件，不能直接用作升级包。

## 构建

在仓库根目录使用带对应 API 的 Android NDK 和 ARM64 Linux 静态构建环境。以下为 NDK 命令示例。构建时自动嵌入 Gralloc 和 Broker。

```sh
# 将 javac、d8 和 NDK 的 clang 加入 PATH，设置 ANDROID_HOME
make -C vmm hosted
```

## 窗口与前台调度

在 Android 上使用内嵌 VDRM 显示代理时，默认随窗口切换整个虚拟机用户态进程树的 CPU 调度组，参考 Anland v5 的整会话模式。显示代理在窗口挂接和脱离时通过独立的 eventfd 通知 VMM。窗口尺寸变化不会再次迁移，连续事件按最终状态处理。

- 窗口挂接后，VMM、显示代理和当前 KGSL 工作进程进入 `/dev/cpuctl/top-app` 与 `/dev/cpuset/top-app`。后续工作进程由 VMM 派生，自动继承分组。
- 窗口脱离或 VMM 正常退出时，恢复两个控制器原有的分组。每次迁移都回读 `/proc/PID/cgroup`。缺少控制器、原组不一致、没有权限或部分失败时，跳过或尝试回滚并写入 `vmm.log`，虚拟机可继续运行。
- 仅使用 VMM 持有的进程号。客体 PID 不参与宿主调度，宿主共享内核工作线程、vCPU 绑定、GPU 频率和 Android 全局策略保持原样。无窗口时仍能运行虚拟机。

启动 VMM 时可设置环境变量 `HOSTED_FOREGROUND_SCHED`。默认值 `auto` 跟随窗口，`off` 或 `0` 关闭，`on` 或 `1` 在启用 VDRM 的整个运行期间保持前台调度。开启可能增加耗电。查看 `vmm.log` 中的 `foreground: top-app` 和 `foreground: restored` 核实切换。

可选的 `HOSTED_FOREGROUND_UCLAMP` 为前台 VMM 和 KGSL 线程设置 Linux 调度器的最低利用率提示。默认关闭，取值为十进制 1 到 1024，0 关闭。仅在前台切组成功后生效，退出前台时撤回。已有其他最低利用率设置的线程会跳过，显示代理和共享内核线程不加提示。内核不支持时仍保留前台分组。提示可能提高功耗，可按设备实测选择数值。

### 运行时核对

在 Termux 中可以按次设置，例如 `HOSTED_FOREGROUND_UCLAMP=420 hosted vm start Arch`。启动器会显式转交两个调度变量。需要关闭前台调度时可用 `HOSTED_FOREGROUND_SCHED=off hosted vm start Arch`。

要为指定的 VDRM 虚拟机保存默认提示，可在宿主私有的 `vms` 目录中放置 `.uclamp-虚拟机名` 文件。例如 `/data/local/hosted-linux/vms/.uclamp-Arch` 中写入一行 `420`，归 root 所有，权限 0600。用 `hosted vm show Arch` 查看已保存的默认值。菜单和命令行在启动时读取它，显式传入的环境变量优先，传入 `HOSTED_FOREGROUND_UCLAMP=0` 可单次停用提示。删除提示文件可恢复默认行为。删除虚拟机配置时也会移除此文件。

在宿主的 `machine` 目录读取 `vmm.log` 后，可用下面的命令核对 VMM 实际状态。切换一次窗口后重新读取。显示代理和 KGSL 子进程的分组也可在各自的 `/proc/PID/cgroup` 中查看。

```sh
pid=$(head -n 1 pid)
cat "/proc/$pid/cgroup"
grep 'uclamp.min' "/proc/$pid/sched"
```

同一设备上普通组和前台组可能拥有相同的可用 CPU 列表。切组不会强制选择大核。若 Android 接管了某个控制器并把进程移到第三个组，恢复时会保留这个新分组。若 VMM 本身已有其他最低利用率设置，整次可选提示都会跳过。

## 从虚拟机启动

在 Hosted 中，进入虚拟机 → 硬件与启动 → 启用 VDRM 显示与输入，确认后返回并保存。开启显示会一起打开 KGSL。关闭显示可保留 GPU，关闭 GPU 会同时关闭显示。旧配置不自动启用显示。打开配套 VDRM Consumer 连接桌面，退出应用后仍可重新连接。

也可从 machine 目录用命令行启动已配置好桌面环境的可信客体。

```sh
./hosted start --gpu kgsl --display-app auto
```

`auto` 每次启动查询 Android 用户 0 的 com.vdrm.consumer。其他用户请在命令行用对应 UID 替换 auto。未显式指定时，VMM 添加 `vkms.create_default_dev=0`。该选项不安装桌面环境、驱动或登录服务。图形模式最多 12 个 KGSL 客户端，每客户端 32 个上下文、2048 个缓冲对象和 128 MiB 导入及分配总量。没有跨客户端共享的 128 MiB 限额，多个应用可显著增加宿主内存压力。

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

VMM 内嵌 gralloc、broker.dex 和 libhosted_broker.so。只需要给实验用 VDRM Consumer 替换 libvdrm_consumer.so。保留原文件以便回滚。配套 0054 客体补丁和 KO 后，JNI 支持键盘、鼠标及十点触控。按一次返回键显示或隐藏虚拟键盘，可在 VDRM 通知栏切换触控板和直接触控。音频暂未实现。

VMM 启动的 app_process 持有事务、真实释放回调和显示池引用。App 只传 SurfaceView 的父图层。静止画面可以重接，杀掉 App 不会释放正在使用的帧。显示进程本身故障或同步栅栏失败仍会停止 VM。此实验只验证了当前设备的双 FD 句柄布局，依赖 Android 框架的 ActivityThread 引导接口。

Guest 的普通 DMA-BUF 不能直接扫描输出。KWin 尝试直接导入时可能记录 EXDEV，随后通过 GPU 合成到 Hosted 池。大批次 KGSL 提交依赖 0053 及配套 KO 和 VMM。

仅在合成测试图下设置 HOSTED_SCANOUT_CAPTURE 为新文件路径，可用以下命令检查各帧的颜色、顺序和释放前一致性。正常版不读回像素。

    tests/gpu/dmabuf/build-wayland.sh /tmp/wayland-test
    # 在 Guest 的 Wayland 会话中运行 wayland-test 240 30
    python3 tests/gpu/dmabuf/check-wayland.py vmm.log guest.console --capture scan.gz --edges

默认严格比对 RGB。--edges 仅允许与当前图像相邻像素方向一致的单级取整。

## Plasma Wayland 与输入

在 Arch Linux ARM 的本地图形会话中使用发行版 startplasma-wayland。将下列变量传给用户级 systemd 服务和当前会话，确保使用配套的 GBM 后端。测试时设置 QSG_INFO=1，在 plasmashell 的 journal 中单独核实 OpenGL VENDOR 和 RENDERER。

```sh
unset QT_QUICK_BACKEND
export GBM_BACKENDS_PATH=/usr/lib/gbm MESA_LOADER_DRIVER_OVERRIDE=kgsl FD_KGSL_ENABLE_DMABUF=1
export QSG_RHI_BACKEND=opengl QSG_RENDER_LOOP=basic QSG_INFO=1
systemctl --user unset-environment QT_QUICK_BACKEND
systemctl --user import-environment GBM_BACKENDS_PATH MESA_LOADER_DRIVER_OVERRIDE FD_KGSL_ENABLE_DMABUF QSG_RHI_BACKEND QSG_RENDER_LOOP QSG_INFO
exec startplasma-wayland
```

App 按 SurfaceView 的实际缩放和居中偏移映射触点，黑边不参与坐标换算。输入经同一个已核验 UID 的 Binder 通道发送给显示进程，再由 VMM 暂存。Guest 约每 10 ms 取一次事件，注册 Hosted Keyboard、Hosted Mouse、Hosted Touch 三个 evdev 设备。输入只送到 Guest，不向 Android 的输入设备写事件。失焦或断开连接时释放按键、鼠标按钮和触点。

请配套使用 0055。每个 KGSL 客户端最多持有 2048 个对象和 32 个上下文，VMM 的总映射预算仍为 128 MiB。旧版本可能在 Plasma 打开多个窗口时触发对象或上下文分配失败。
