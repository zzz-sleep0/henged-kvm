# ARM64 上的 Hosted Linux

[English](README.md) · **简体中文**

Hosted Linux 可以在不依赖 EL2 的 Android ARM64 宿主上运行一个独立的、经过修改的 Linux 内核。客体和宿主都在 EL1 执行。宿主内核模块管理 vCPU，用户态虚拟机监控器（VMM）提供磁盘和网卡。

> **请只在测试设备上运行可信客体。** 两个内核之间没有硬件隔离。客体出错或卡死可能损坏宿主状态，甚至导致宿主死机。停止请求需要等客体发起宿主调用，或把物理中断交还给宿主，才能生效。

**[下载运行包](https://github.com/zzz-sleep0/hosted-linux-guest/releases/latest)** · [安装说明](#安装运行包)

## 在 KernelSU 中安装

1. 使用包含 `Hosted-Linux.zip` 的新版本。直接在模块管理器安装这个 ZIP，按提示重启。安装器按宿主内核选择 Android 14 / 6.1 或 Android 15 / 6.6。6.6 仅做了离线验证。旧版 v0.1.0 请使用下方的手动安装方式。
2. 打开 **Hosted Linux → WebUI → 手动加载 KO**。首次安装不会自动加载。加载成功后，可自行开启「开机加载内核模块」。此开关不会启动客体。宿主内核版本或运行包校验清单变化后，须重新手动加载并开启。
3. 将可信的 ARM64 `rootfs.squashfs` 放在手机的 `Download` 目录，进入「磁盘」导入。ZIP 不含发行版根文件系统。默认写入在关机后丢失。要持久化，还需导入 `rootfs.ext4`，在「硬件」选择持久盘并保存。
4. 在「概览」启动，进入「串口」查看输出。默认 1 vCPU、512 MiB、无网卡。需要联网时在「硬件」配置可达的 IPv4 DNS。WebUI 按行发送，密码等敏感输入请在 root 终端执行 `cd /data/adb/hosted/machine && ./hosted console` 后输入。

在客体内执行 `systemctl poweroff` 正常关机。KO 保持加载，直到手动卸载或重启手机。升级前先关机并卸载 KO。磁盘和配置在 `/data/adb/hosted/`，卸载管理模块时也会保留。原有 `/data/local/tmp/hl` 目录不会自动迁移。两个环境不能同时运行。

## 当前能力

本实验分支支持单客体、1–8 个 vCPU。默认使用宿主 CPU 0–7。用 `./hosted start --cpus 3 --pin 6,2,4` 将 vCPU 0、1、2 分别绑定到在线宿主核 6、2、4。客体内 `cat /sys/devices/system/cpu/online` 应显示 `0-2`。目前仅支持启动时一对一绑核。

真机测试中，Arch Linux ARM 已在 Android ARM64 宿主上启动到 systemd 登录界面，可通过 `hvc0` 交互。已验证文件在冷启动后仍然存在，DHCP 和 DNS 可用，能用 pacman 安装 `fastfetch`。

**Adreno 硬件加速（实验）**默认关闭。配套使用本分支的客体内核、KO 和 VMM，在「虚拟机 → 硬件与启动 → 启用 GPU 加速」中确认，或给 `hosted start` 加 `--gpu kgsl`。客体需要支持 KGSL 的 Mesa，已验证 Vulkan 计算和 OpenGL ES 离屏绘图。命令会交给 Android 的真实 GPU 执行，请只运行可信程序。详见[配置、限制与真机测试](docs/HOSTED-KGSL.md)。

| 组件 | 职责 |
|---|---|
| [客体 Linux](docs/PATCH-SERIES.md) | 适配启动环境，通过 Hosted ABI 执行半虚拟化操作。Linux 标准的 `virtio-blk` 和 `virtio-net` 驱动共用 Hosted VirtIO 传输层。 |
| [宿主内核模块](loader/ko-hosted/) | 管理 VM 和 vCPU 生命周期、客体内存、CPU 上下文、虚拟时间、中断交接和设备通知。 |
| [用户态 VMM](vmm/) | 处理 VirtIO 配置、队列和磁盘镜像读写，可通过 libslirp 提供 IPv4 网络。 |

通过单一设备 `/dev/hkvm` 提供[管理 ioctl](abi/hosted-uapi.h) 和[设备帧](abi/hosted-io.h)。请配套更新 KO、Guest 和 VMM。

数字兼容模式下进入虚拟机后，按 **4 → 3** 从绝对路径复制 ext4 或 SquashFS，或按 **4 → 4** 把 rootfs 压缩包写入稀疏 ext4。按 **4 → 8** 将离线盘导出为 tar。**3 → 6** 管理配套固件的启动选项。用 **5** 保存[命名虚拟机](vmm/README.md#磁盘库与命名虚拟机)，再选 **1** 启动。一次运行一台。已停止新导入 QCOW2，旧版 Hosted 线性副本仍可导出。

参见[使用 Ubuntu 原版 initramfs 启动](docs/EXTERNAL-INITRD.md)，了解命令行、验证镜像和已知限制。

CI 产物 `hosted-vmm-arm64` 包含单个静态可执行文件。加载配套 KO 后可从 machine 目录直接运行

```sh
./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4
```

## 在已部署的 Android 设备上运行

手机上已有配套启动文件和根文件系统后，在 Termux 中打开中文菜单。

```sh
tsu
cd /data/local/tmp/hl/machine
./hosted
```

首页按最近成功启动时间排列虚拟机。新建虚拟机或磁盘可通过 curl 从 LXC Images 下载 ARM64 rootfs 并核对 SHA-256，或输入绝对路径导入 rootfs 压缩包、整盘 ext4。启动只使用私有副本，导入后可单独确认删除外部源文件。LXC 容器镜像可能缺少虚拟机启动或串口登录所需的服务。用 ↑ ↓ 选择，Enter 打开，Esc 返回上一级，Ctrl+C 回首页。首页选择「退出 Hosted」退出，后台客体继续运行。串口中按键交给客体，单独输入 `.exit` 返回。

进入虚拟机后可管理硬件、启动参数和磁盘。离开有更改的配置页时，用 ← → 选择保存、放弃或取消，按 Enter 确认。磁盘导入、删除和密码更新是独立操作，放弃配置不会撤销这些操作。

「修改登录密码」适用于已关机且未挂载的私有可写 ext4 整盘。输入已有用户名和两次新密码，会解除该账户的密码锁定。需要容纳临时稀疏副本的空间，共用此盘的虚拟机都会受影响。

以下数字路径用于 `TERM=dumb ./hosted menu` 兼容模式。

| 入口 | 操作 |
|---|---|
| 1 | 已启动时显示电源操作，可进入串口关机、重置或强制停止 |
| 3 | 核数、绑核、内存、网络和 Linux 启动 |
| 4 | 管理磁盘，导入或导出 rootfs |
| 5 | 保存当前配置，默认配置可另存为命名虚拟机 |
| 7 | 返回虚拟机列表 |
| 6 | 状态、日志、校验和高级操作 |

**4 → 4** 建盘时选 **1** 可重设已有用户密码（包括解除 root 密码锁定）或创建普通用户，选 **2** 保持原账户。只在本机隐藏提示下输入密码，仅修改新盘，发行版登录策略仍然有效。

关机并确认镜像未挂载后，选 **4 → 5** 输入目标总容量（整数 GiB）。稀疏扩容需要容纳数据副本和文件系统元数据，后续写入也会消耗宿主空间。**4 → 6** 可查看实占及管理唯一备份 `../rootfs.ext4.bak`。扩容成功或手动备份成功会替换旧备份。恢复会丢弃备份后的修改。启动验证后，关机并选 **4 → 6 → 3** 可删除备份。

也可显式执行 `./hosted menu`。保留了原命令行接口，方便脚本调用。客体已运行时跳过 `start`。

```sh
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

可写磁盘支持 `fstrim` 和写零。宿主文件系统支持文件打洞时，丢弃空闲块可释放实际占用的空间。客体在挂载根盘前从 Android 获取一次实时时间，后续校时由客体自行管理。

运行包的 VMM 已包含 libslirp。启动前将一个可达的 IPv4 DNS 服务器地址写入 `machine/net.dns`。客体通过 DHCP 获取地址、路由和 DNS，VirtIO 网卡通告的 MTU 为 1500。若要关闭网卡，移除该文件。

## 安装运行包

[构建工作流](.github/workflows/build.yml) 只编译一次客体和 VMM，同一份后端源码按 KMI 分别编译。按**宿主内核**的 `uname -r` 选择 Actions 产物。当前目标为 ARM64、4 KiB 页、39 位内核虚拟地址。

| 宿主内核示例 | 运行包 | 单独的模块与固件 |
|---|---|---|
| `6.1.157-android14-…` | `hosted-machine-android14-6.1` | `hosted-android14-6.1` |
| `6.6.127-android15-…` | `hosted-machine-android15-6.6` | `hosted-android15-6.6` |

从 Release 下载对应的 `hosted-machine-<KMI>.tar.gz` 和同名 `.sha256` 文件。6.1 已有真机测试，6.6 目前仅通过离线验证。若下载 Actions ZIP，先解压并将其中的 `SHA256SUMS` 改名为对应的 `.tar.gz.sha256` 文件名。将压缩包、校验文件和可信的 `rootfs.squashfs` 放进手机上新的私有目录。在该目录以 root 执行下列命令，按宿主修改 KMI。升级前请正常关闭旧虚拟机，在新环境验证通过前保留旧目录和原持久盘。

```sh
set -e
umask 077
KMI=android14-6.1
test ! -e machine
sha256sum -c "hosted-machine-$KMI.tar.gz.sha256"
tar -xzf "hosted-machine-$KMI.tar.gz"
cd machine
chmod 700 . hosted
sha256sum -c SHA256SUMS
cp SHA256SUMS checksums
sha256sum ../rootfs.squashfs >> checksums
./hosted verify
```

包内含 VMM、KO、已拼接的固件和 KMI 标记。根文件系统需另备，记录其哈希前请先确认来源。也可在 `chmod` 后直接运行 `./hosted`，选择 **7**。首次使用会校验包内四个文件与宿主版本，确认后生成包含底盘哈希的 `checksums`。已有清单只读校验。能否加载仍由目标内核决定。

### 先用临时盘试机

可选的 `hosted-smoke-arm64` 产物提供一个小型 BusyBox 测试环境。用测试包自带的校验文件核对压缩包，解压到空目录，再执行 `cd smoke && sha256sum -c SHA256SUMS`。单独在另一目录校验运行包，然后把运行包中的 `machine/` 解压到 `smoke/` 内，按上面的步骤生成 `machine/checksums`。两包的同名校验文件须分开放。请勿接入个人持久盘。

1. 在 `smoke/machine` 内执行 `./hosted start --cpus 1`。等 `./hosted status` 显示 `Guest off`，用 `./hosted log` 查看 `SMOKE PASS read-only`。
2. 在同一个测试目录执行 `touch persistent` 后再次启动。日志应有 `SMOKE PASS BLKZEROOUT`、`SMOKE PASS FITRIM` 和 `SMOKE PASS clean remount`。写零测试在 ext4 末端之外的预留区执行，前后均有保护页。
3. 关机后第三次启动，应出现 `SMOKE PASS cold boot` 并成功只读重挂载。测试会自动关机。每次启动会覆盖 `console` 和 `vmm.log`，需要时先保存。出现任何 `SMOKE FAIL` 都表示测试失败。

## 构建与验证

使用运行包时可以跳过以下构建步骤。

1. **客体内核**　通过 GitHub Actions 运行 [build-hosted](.github/workflows/build.yml)。工作流在 ARM64 环境上按编号应用补丁，使用 LLVM 18 构建固定版本的 Linux v7.4-rc5。解压 `guest-arm64-4k`，保留目录结构、隐藏文件 `.config` 和 ABI 头文件。
2. **宿主模块**　准备[与目标 Android 内核匹配的构建目录](docs/LOCAL-KO-BUILD.md)，包括生成的头文件、符号 CRC 和所需的 BTF 文件。在原生 ARM64 Linux 环境中设置下方路径，使用新的打包目录。
3. **用户态 VMM**　默认构建可运行无需联网的离线测试。网络版还需安装 libslirp、GLib 和 PCRE2 的开发文件与静态库。 磁盘转换需要 libarchive、libsquashfs、libext2fs 及压缩库，完整依赖列表见构建工作流。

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
| `machine/kernel` | 使用包内的 KMI 标记。针对当前宿主单独构建时可使用其完整的 `uname -r` |
| `machine/checksums` | 确认文件正确后，在 `machine/` 内执行 `sha256sum hosted input hosted_guest.ko kernel ../rootfs.squashfs > checksums` |

## 延伸阅读

- [VMM 使用与测试](vmm/README.md) · [VirtIO 数据路径](docs/HOSTED-VIRTIO.md)
- [客体补丁架构](docs/GUEST-PATCH-ARCHITECTURE.md) · [KO 运行时](docs/KO-RUNTIME-ARCHITECTURE.md)
- [宿主调用 ABI](docs/HOSTED-ABI-MATRIX.md) · [状态归属](docs/HOSTED-STATE-MATRIX.md) · [上下文切换约定](docs/SYSTEM-STATE-CONTRACT.md)
- [KVM/ARM64 覆盖情况](docs/KVM-HOSTED-COVERAGE.md) · [已退役的 KPM 实现](docs/KPM-RUNTIME.md)
