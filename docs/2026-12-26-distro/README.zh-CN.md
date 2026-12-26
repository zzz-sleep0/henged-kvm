# 手机实测记录 · 从原版 EDK2 到 Debian 13 的登录提示

> 本文记录测试当时的版本和配置。当前进展见[项目首页](../../README.md)。原始日志、磁盘和本地构建目录未随源码分发。

2026 年 12 月 26 日，LXC Images 发布的 Debian 13 Trixie ARM64 虚拟机盘在手机上完成首次启动。原版 QEMU 11.1.4 通过 `/dev/kvm` 使用 Sparse-Henge 的 EL1 后端。固件、GRUB、内核、initramfs 和用户空间均保留发行版或 QEMU 提供的版本。测试期间没有启用 TCG、指定外部内核、注入登录凭据或关闭 Guest 服务。

## 三份输出怎样对上同一次启动？

- PL011 记录 EDK2 从 PCI SCSI 磁盘启动，GRUB 选择 Debian GNU/Linux，加载 `6.12.122+deb13-arm64` 和 initramfs。
- PCI 串口 显示 `Debian GNU/Linux 13`、`ttyS0` 和主机名后的 `login:`。默认内核参数是 `quiet console=tty1 console=ttyS0`。只看 PL011 会以为机器停在了 GRUB。
- 本次临时写入层的启动消息 记录内核命令行、EL1、KPTI、SCSI 设备和根分区。systemd 检测到 KVM，挂载 EFI 分区，启动串口登录服务，完成 `incus-growpart.service`，达到多用户目标和默认目标，最后报告 `Startup finished`。

这三份输出对应同一轮 QMP 记录。脚本在启动前核对模块 Build ID、KVM 加速器、设备引用、EL1 计数器和临时盘的 backing。QEMU 使用 `-accel kvm,kernel-irqchip=off`，一个 vCPU 固定在物理 CPU 7，内存 1,024 MiB，机器为 `virt,highmem=off,gic-version=2,acpi=off`。设备包括 PCI 16550A、PL011、virtio-rng-pci、virtio-scsi-pci 和 scsi-hd。无外部网络。

## 第一次原盘启动通过时的记录

| 项目 | 实测值 |
|---|---:|
| QEMU 开始运行到发现登录提示 | 278.88 秒 |
| QEMU 开始运行到观察结束 | 339.21 秒 |
| vCPU 线程 CPU 时间 | 283.98 秒 |
| Guest 的 systemd 启动时间 | 280.086 秒 |
| 磁盘读取 / 写入 | 146,196,480 / 12,272,128 字节 |
| Guest SVC / 注入 IRQ | 612,628 / 54,952 |
| 间接分支 / 向量内完成 | 371,399,256 / 371,399,256 |
| 完整进入执行窗口 / KVM_RUN | 50,005,441 / 335,503 |
| 模拟失败 | 0 |

登录提示按约一秒的周期采样。systemd 给出自己的内核和用户空间耗时。登录服务可以早于默认目标就绪，两个时钟也有不同起点。这轮测试在登录提示出现后继续观察了 60 秒，随后通过 QMP 停止。结果中的 `running` 是观察结束时的状态。写入量包含临时层上的所有 Guest 写入。没有测量持久化重启或多核性能。

## 怎样复现？

在 `el1kvm` 目录下执行。手机内核为 `6.1.157-android14-11-o-g7cdd565ce1ed`，4 KiB 页，宿主 VA 为 39 位。此次模块的 Build ID 为 `1bc82298f6b24d646b4aeff09ddfe9e4dda81a22`。脚本检查当前已加载模块与本地 `el1kvm.ko` 是否匹配，不会装卸模块。仅使用可信 Guest。

```sh
make check-device-distro DEVICE_ARGS='--cpu 7'
```

每次创建一个新的 `.distro-日期-时间` 目录。可用 `DISTRO_OUT` 指定一个尚不存在的目录。默认磁盘位于 `../artifacts/images/debian-trixie-arm64-default-20261225.qcow2`。下载大小为 363,432,448 字节，虚拟容量为 4 GiB。保留了下载地址、服务端摘要清单和本地文件校验值。服务器可能轮换历史构建，主机本地已经有完整磁盘。

原始 qcow2 保持只读。`snapshot=on` 让 Guest 的写入落入临时层，变量区使用 EDK2 NVRAM 模板的独立副本。退出时重新校验原盘、固件和变量模板。原盘只读不妨碍 Guest 把 ext4 重新挂为读写。

[检查脚本](../../el1kvm/tests/check_distro.py)按这份磁盘的 SHA-256 启用专用检查。通过 QMP 核对本次 QEMU 的临时层文件名，只读提取临时层前 64 MiB 内可见的未压缩 `MESSAGE` 字段，筛选关键启动消息。文件按出现位置排列，不保证时间顺序。这些节选用于确认指定的里程碑，无法枚举所有日志或所有失败单元。首轮原盘启动时单独提取了这些消息，后续已整合进脚本。替换镜像时，用 `DISTRO_IMAGE` 和 `DEVICE_ARGS='--cpu 7 --sha256 …'` 指定可信原盘及其摘要。其他镜像仅执行通用的串口、UEFI、GRUB、磁盘和虚拟 CPU 检查。

## 从登录提示到 Guest 自行关机

第二次使用相同的只读原盘和一份新的临时层。运行下面的命令可以把关机也纳入检查。

```sh
make check-device-distro DEVICE_ARGS='--cpu 7 --powerdown'
```

启动统计显示 301.19 秒时检测到登录提示，361.84 秒时完成观察。systemd 启动消息记录了 `sda2` 已覆盖可用空间、扩容服务正常结束和默认目标完成。随后 QEMU 通过 `system_powerdown` 模拟按下电源键。串口输出了 `reboot: Power down`，QMP 事件依次记录了 `POWERDOWN`、`SHUTDOWN` 和 `STOP`。其中 `guest=true`，原因为 `guest-shutdown`。从按键到脚本观察到关机用时 25.10 秒，模块累计收到一次系统事件，模拟失败数仍为零。

本轮固件与 GRUB · 命令和采样 · QEMU 标准错误

## 当时卡在哪里？

| 留存的证据 | 观察和处理 |
|---|---|
| 首次取指失败 | 精简 Linux 版本的模块停在 `0x74937524`。增加 48 位影子页表和对应的虚拟 TCR 处理。 |
| 调试寄存器 | Linux 执行 `MSR DBGBCR0_EL1, X2`。实现第一组断点和观察点寄存器的复位语义。 |
| HINT 和 CTR_EL0 | 进入动态链接用户态。按虚拟 CPU 能力处理兼容 HINT，根据 UCT 允许读取或注入异常。 |
| 设备超时 | systemd 等待串口和 EFI 卷超时。保留 KPTI 和原始服务超时设置，复用八组影子页表。 |
| 缓存前 和 缓存后 | 两次诊断启动中，客体内核报告挂载 `vda2` 的时间分别为 116.63 秒和 52.53 秒。单次记录不足以外推稳定加速比。 |
| 磁盘名称不匹配 | 发行版构建配置节选指定 `/dev/sda2`。改用 virtio-scsi 后，原盘服务顺利完成。 |
| 首次 SCSI 诊断 | 在临时层将首个 GRUB 项的控制台切到 PL011 后看到了登录提示。旧脚本只等 10 秒，未能证明扩容服务完成，判为未通过。正式验收保留原盘参数。 |

[架构文档](../../ARCHITECTURE.zh-CN.md)解释影子页表、幽灵内存和 EL0 线程指针的处理。源码补丁覆盖相对于上一轮 `7de5e2ed4845f207f96f7f5a5c7db77cda5a70b1` 基线的 16 个文件，在独立目录用 `patch -p1` 正反应用并逐字节验证。源码和模块摘要在 `el1kvm` 目录校验。工作目录和调试信息变化可能影响重新构建的模块摘要。

DDK 构建检查提示本地 Clang 21.1.8 与内核使用的 Clang 17.0.2 不同，模块已在这台手机上加载运行。离线检查覆盖 ABI、地址翻译和异常处理。真机功能回归包含 ioctl、非活动页表失效、EL0 线程指针刷新、11 个 QEMU 用例及在线迁移。

## 如何看待剩下的提示？

固件仍报告 TRNG 初始化失败、部分映像启动失败和 TPM 不可用。Debian 首次启动时在根目录只读阶段忽略了一次 preset 写入失败，内核报告缺少无线监管数据库 `regulatory.db`。诊断模式的 initramfs 还提示缺少 fsck。原盘日志随后显示根分区已转为读写，默认启动目标已完成。当前结果限于单 vCPU 和这份磁盘的首次启动，未验证密码登录、图形桌面、外部网络或与 EL2 等价的安全隔离。
