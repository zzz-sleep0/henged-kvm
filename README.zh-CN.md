# ARM64 上的 Hosted Linux

[English](README.md) · **简体中文**

Hosted Linux 可以在不依赖 EL2 的 Android ARM64 宿主上运行一个独立的、经过修改的 Linux 内核。客体和宿主都在 EL1 执行。宿主内核模块管理 vCPU，用户态虚拟机监控器（VMM）提供磁盘和网卡。

> **请只在测试设备上运行可信客体。** 两个内核之间没有硬件隔离。客体出错或卡死可能损坏宿主状态，甚至导致宿主死机。停止请求需要等客体发起宿主调用，或把物理中断交还给宿主，才能生效。

## 当前能力

本实验分支支持单客体、1–8 个 vCPU。默认使用宿主 CPU 0–7。用 `./hosted start --cpus 3 --pin 6,2,4` 将 vCPU 0、1、2 分别绑定到在线宿主核 6、2、4。客体内 `cat /sys/devices/system/cpu/online` 应显示 `0-2`。目前仅支持启动时一对一绑核。

真机测试中，Arch Linux ARM 已在 Android ARM64 宿主上启动到 systemd 登录界面，可通过 `hvc0` 交互。已验证文件在冷启动后仍然存在，DHCP 和 DNS 可用，能用 pacman 安装 `fastfetch`。

| 组件 | 职责 |
|---|---|
| [客体 Linux](docs/PATCH-SERIES.md) | 适配启动环境，通过 Hosted ABI 执行半虚拟化操作。Linux 标准的 `virtio-blk` 和 `virtio-net` 驱动共用 Hosted VirtIO 传输层。 |
| [宿主内核模块](loader/ko-hosted/) | 管理 VM 和 vCPU 生命周期、客体内存、CPU 上下文、虚拟时间、中断交接和设备通知。 |
| [用户态 VMM](vmm/) | 处理 VirtIO 配置、队列和磁盘镜像读写，可通过 libslirp 提供 IPv4 网络。 |

通过单一设备 `/dev/hkvm` 提供[管理 ioctl](abi/hosted-uapi.h) 和[设备帧](abi/hosted-io.h)。请配套更新 KO、Guest 和 VMM。

CI 产物 `hosted-vmm-arm64` 包含单个静态可执行文件。加载配套 KO 后可从 machine 目录直接运行

```sh
./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4
```

## 在已部署的 Android 设备上运行

以下命令假定手机上已有配套启动文件和根文件系统。在有 root 权限的 Termux 中执行。若客体已经运行，跳过 `./hosted start`。

```sh
tsu
cd /data/local/tmp/hl/machine
./hosted status
./hosted start
./hosted console
```

使用客体自己的账户登录。单独输入一行 `.exit` 即可断开控制台，客体继续运行。在 Android 端执行 `./hosted log` 可查看启动日志。

**正常关机时，先在客体内执行 `systemctl poweroff`。** 后台实例退出时自动卸载模块，用 `./hosted status` 确认。对运行中的虚拟机强制执行 `stop` 或 `reset` 可能丢失尚未刷盘的数据。

## 磁盘与网络

| 模式 | `/data/local/tmp/hl` 下的文件 | 重启后保留的内容 |
|---|---|---|
| 默认模式 | `rootfs.squashfs`，运行时叠加内存写入层 | 仅保留原始镜像内容 |
| 持久化模式 | `rootfs.ext4` 和标记文件 `machine/persistent` | 写入 ext4 的文件、软件包和设置 |

如需创建新的 4 GiB 稀疏镜像，在 Linux 构建环境中将原始镜像放到仓库根目录，以 root 身份执行以下命令。

```sh
vmm/make-ext4-root rootfs.squashfs rootfs.ext4 4096
```

客体关机后，将新镜像放到手机上的上述目录，权限设为 `0600`，并在该目录执行 `touch machine/persistent`。VMM 仍会校验原始 SquashFS 文件，请保留它。转换只读取原始镜像，内存写入层里的临时改动不会迁移。启动后可在客体内执行 `findmnt /` 确认根盘挂载方式。

需要网络时，使用 `SLIRP=1` 构建 VMM，启动前将一个可达的 IPv4 DNS 服务器地址写入 `machine/net.dns`。客体通过 DHCP 获取地址、路由和 DNS。若要关闭网卡，移除该文件。

## 构建与验证

Android 14 GKI 6.1 可直接从 Actions 下载 **hosted-android14-6.1**，解压到 `bundle/` 并校验。包内包含模块、KMI 标记和配套固件，可跳过下方客体和模块的本地构建步骤。

1. **客体内核**　通过 GitHub Actions 运行 [build-hosted](.github/workflows/build.yml)。工作流在 ARM64 环境上按编号应用补丁，使用 LLVM 18 构建固定版本的 Linux v7.4-rc5。解压 `guest-arm64-4k`，保留目录结构、隐藏文件 `.config` 和 ABI 头文件。
2. **宿主模块**　准备[与目标 Android 内核匹配的构建目录](docs/LOCAL-KO-BUILD.md)，包括生成的头文件、符号 CRC 和所需的 BTF 文件。在原生 ARM64 Linux 环境中设置下方路径，使用新的打包目录。
3. **用户态 VMM**　默认构建可运行无需联网的离线测试。网络版还需安装 libslirp、GLib 和 PCRE2 的开发文件与静态库。

```sh
GUEST_DIR=/path/to/guest-arm64-4k
KDIR=/path/to/host/kernel-build
(cd "$GUEST_DIR" && sha256sum -c SHA256SUMS)
python3 tools/check-system-state.py . "$GUEST_DIR"
make -C loader/ko-hosted KDIR="$KDIR" GUEST_DIR="$GUEST_DIR" \
  LLVM=-18 W=1 BUNDLE_DIR="$PWD/bundle" bundle
(cd bundle && sha256sum -c SHA256SUMS)
make -B -C vmm LDFLAGS=-static check
# 可选的网络版构建
make -B -C vmm SLIRP=1 LDFLAGS=-static check
```

构建过程不会加载内核模块。离线检查通过后，仍需在目标设备上验证厂商内核能否加载模块，以及客体能否正常启动。

## Android 部署目录

在 `/data/local/tmp/hl/machine` 下运行 `./hosted start`，自动校验文件、加载模块并后台启动，默认内存 512 MiB。收到第一段串口输出后即可用 `./hosted console` 跟踪启动。将 `machine/` 设为仅 root 可访问。另行准备兼容的 ARM64 根文件系统，配置 systemd 和 `hvc0` 串口登录。

| 文件 | 内容 |
|---|---|
| `machine/hosted` | 构建生成的 `vmm/hosted`，需有执行权限 |
| `machine/hosted_guest.ko` | 已校验启动包中的宿主模块 |
| `machine/input` | 将 `bundle/hosted-linux-guest/` 中的 `Image`、`System.map` 和 `guest.dtb` 按此顺序二进制拼接 |
| `machine/kernel` | 使用 `bundle/kernel` 中的 `android14-6.1`，也可填写宿主完整的 `uname -r` |
| `machine/checksums` | 确认文件正确后，在 `machine/` 内执行 `sha256sum hosted input hosted_guest.ko kernel ../rootfs.squashfs > checksums` |

## 延伸阅读

- [VMM 使用与测试](vmm/README.md) · [VirtIO 数据路径](docs/HOSTED-VIRTIO.md)
- [客体补丁架构](docs/GUEST-PATCH-ARCHITECTURE.md) · [KO 运行时](docs/KO-RUNTIME-ARCHITECTURE.md)
- [宿主调用 ABI](docs/HOSTED-ABI-MATRIX.md) · [状态归属](docs/HOSTED-STATE-MATRIX.md) · [上下文切换约定](docs/SYSTEM-STATE-CONTRACT.md)
- [KVM/ARM64 覆盖情况](docs/KVM-HOSTED-COVERAGE.md) · [已退役的 KPM 实现](docs/KPM-RUNTIME.md)
