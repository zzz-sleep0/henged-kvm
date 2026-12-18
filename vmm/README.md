# Hosted VMM 与 VirtIO 设备

支持可信 ARM64 EL1 单 Guest、1–8 个 vCPU。各 vCPU 工作线程保存执行现场。Android 拥有物理中断、定时器和调度权。Guest 与宿主共享 EL1，错误的 Guest 可以使手机失去响应。只在已验证的测试宿主上使用配对的 KO、Guest 和根文件系统。

## Termux

后台管理和串口都由 hosted 提供。执行 tsu 后运行

    cd /data/local/tmp/hl/machine
    ./hosted

交互终端中直接运行会打开中文菜单，也可以用 `./hosted menu`。数字加回车即可操作，不依赖方向键或组合键。直接回车刷新首页。选择 0 退出菜单，已启动的后台虚拟机继续运行。在非终端环境中无参数运行只显示帮助。

| 按键 | 功能 |
|---|---|
| 1 | 预览配置，选 1 后台启动或 2 启动并进入串口 |
| 2 | 连接当前目录的 hvc0，在空行输入 `.exit` 返回菜单 |
| 3 | 修改 vCPU 数、绑核或内存。绑核可输入 `6 2 4` 或 `6,2,4`，自动设为三核。内存范围为 160–2048 MiB |
| 4 | 下次使用临时写入层或已有的 ext4 持久盘，设置 IPv4 DNS 或关闭网卡。还可进入磁盘库、Linux 启动设置和路径直连。无网络版会标明限制 |
| 5 | 查看 vCPU、活跃掩码、调用计数、串口日志、VMM 日志或原始 HKVM_STATUS |
| 6 | 向当前串口发送一行。请勿在这里输入口令 |
| 7 | 校验安装。首次使用时确认底盘来源，程序核验 SHA256SUMS 和 KMI 后为自备底盘记录哈希。已有 checksums 不会被改写 |
| 8 | 串口内正常关机，或另行确认重置、强制停止。菜单不会自动发送关机命令 |
| 9 | 命令用法、恢复默认设置、手动加载模块后的预演、前台运行和资源释放 |

### Linux 直接启动

| 菜单 | 操作 |
|---|---|
| 4 → 7 → 1 | 输入名称和源文件绝对路径，导入 raw ext4 或独立 QCOW2 到私有目录。确认后选为终端启动盘。 |
| 4 → 8 → 1 / 2 | 使用配套内核或指定本地 Image。启动时校验与 input 内的 Hosted Image 完全一致。 |
| 4 → 8 → 3 / 4 | 自动检测或要求从磁盘读取 initramfs。Ubuntu Noble 官方镜像建议保留自动检测。 |
| 4 → 8 → 5 / 6 | 使用内置 /init 或输入外部 initramfs 的绝对路径。 |
| 4 → 8 → 7 / 8 | 设置或清除追加参数。手动指定时记得提供根设备，例如 `root=/dev/vda1 rw`。 |
| 4 → 9 → 1 / 2 / 3 | 只读直连、确认后直接写原盘、取消直连。支持 raw 和 Hosted 导入后的线性 QCOW2。 |

直连路径在本次菜单内优先于磁盘库。选择库中的启动盘会取消直连。退出后保留磁盘库的选择，其他启动参数随本次菜单结束而清除。通过 1 查看启动预览。详见[原版 initramfs 与磁盘布局](../docs/EXTERNAL-INITRD.md)。

关机并确认镜像未挂载后，选 **4 → 5** 输入目标总容量（整数 GiB）。稀疏扩容需要容纳数据副本和文件系统元数据，后续写入也会消耗宿主空间。**4 → 6** 可查看实占及管理唯一备份 `../rootfs.ext4.bak`。扩容成功或手动备份成功会替换旧备份。恢复会丢弃备份后的修改。启动验证后，关机并选 **4 → 6 → 3** 可删除备份。

首页的“当前”来自后端状态，“下次”只作用于本次菜单的后续启动。退出菜单后恢复默认值，`persistent` 和 `net.dns` 保持原样。切换磁盘不会创建、格式化或迁移镜像。进入持久模式后，客体对 ext4 的实际写入会保留。前台 `run` 直接连接标准输入输出，使用客体关机退出。

也可沿用命令行操作。

    ./hosted start
    ./hosted console

`./hosted verify` 核对 checksums 中的 hosted、input、hosted_guest.ko、kernel 和 ../rootfs.squashfs，再检查宿主架构、页大小与内核版本。按[安装步骤](../README.zh-CN.md#安装运行包)选择 android14-6.1 或 android15-6.6 的包。start 收到第一段串口输出就返回，登录可能还需要几十秒。进程持有 pid 文件锁，串口使用 keys FIFO 和 console 日志。启动失败可检查 vmm.log。前台 run 由调用者自行加载和卸载 KO。

看到 login 提示后使用 Guest 自己的账户。输入按字节转发，由 Guest 的终端驱动负责回显、退格和口令隐藏。Termux 输入法尚未提交的候选文字不会传给 Guest。方向键等转义序列原样传递。

在空行输入 .exit 并回车，或按 Ctrl-]，可以离开控制台，Guest 继续运行。行首与 .exit 匹配的前缀暂留本地，不显示。一旦不匹配便转发，例如 ./ 和 .profile。若要单独发送整行，仍可使用 ./hosted send。

console 文件由 root 读写，保留本次启动的 Guest 输出，下次 start 时截断。不要把口令作为命令行参数。回到 Android 后可以使用

    ./hosted status
    ./hosted log
    ./hosted reset
    ./hosted stop

reset 异步接受，在同一 VMM 内重新加载内存。stop 终止 Guest 并卸载模块。这两种操作都可能丢失 Guest 尚未下发的写入。使用可写盘时，先在 Guest 内执行 `systemctl poweroff`，后台 VMM 退出时自动卸载模块。Android 结束 VMM 进程也会请求停止 Guest。控制台日志占用宿主磁盘，当前适合短期调试。

## 从源代码构建

在 ARM64 Linux 上执行 make -B -C vmm LDFLAGS=-static check。按 docs/LOCAL-KO-BUILD.md 为当前补丁集的 GitHub Actions Guest 生成配套 KO。验证固件摘要后，依次拼接 Image、System.map 和 guest.dtb 生成 input。后台启动使用 root 私有的 /data/local/tmp/hl/machine 目录和上级的 rootfs.squashfs。machine 下放 hosted、input、hosted_guest.ko、kernel 和 checksums。kernel 记录配套 KMI 或宿主完整的 uname -r，checksums 覆盖前四个文件及 ../rootfs.squashfs。安装 libssl-dev、libext2fs-dev 和 comerr-dev 以编译 SHA-256 校验和磁盘启动支持。确保 hosted 可执行。

加载配套 KO 后可直接执行 `./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4`。标准输入输出连接 hvc0。用 `./hosted --help` 查看命令。默认 512 MiB、8 核、只读盘、无网卡。

`./hosted start` 同样接受 `--memory MiB`、`--cpus N` 和 `--pin LIST`。只指定列表时按列表长度启动，只指定核数时从宿主 CPU 0 顺序分配。列表按 vCPU 编号排列，要求宿主核在线且互不重复。客体通过 maxcpus 限制启动核数，设备树仍描述八个可能的 CPU。运行中不支持改绑或热插拔。

## 运行边界

参考 Linux 6.1 virt/kvm/kvm_main.c 的 vCPU 文件、KVM_RUN 用户态退出及阻塞唤醒流程。当前 VM 的生命周期仍由模块管理。/dev/hkvm 是单实例独占的 misc 设备，采用 poll、read、write，帧格式见 abi/hosted-io.h。不兼容 KVM ioctl。VirtIO 配置请求等待期间，工作线程保留切换栈，不支持跨线程恢复或迁移。

- HIO_RUN 只接受刚通过启动预演的 VM 和匹配的控制序列。每次打开只能启动一次。磁盘容量由 VMM 通过 VirtIO 配置提供。
- 设备帧使用 HIO_VERSION 2，管理命令使用 HKVM_COMMAND。KO 和 VMM 须同步更新。HIO_VIO_EXIT 和 HIO_VIO_REPLY 传递配置操作及结果。队列通知走 eventfd，VMM 通过 HVI_READ 和 HVI_WRITE 访问客体物理内存，通过 HIO_VIO_IRQ 请求中断。
- 同时最多一个请求。工作线程仅在可调度的宿主上下文等待，应答、控制请求或 5 秒超时结束等待。停止和重置先处理退出，超时作为设备失败返回 Guest。最后一个 VMM 文件引用关闭会请求停止。无法保证收回不再执行 hostcall 或 IRQ 交接的 CPU。
- HIO_TX 和 HIO_RX 使用 64 KiB 输出队列及 4 KiB 输入队列。输出拥塞允许丢弃并在结束时报告，输入空间不足时返回 EAGAIN。接收队列有新数据时唤醒空闲 vCPU。IDLE 或 EVENT_POLL 返回 HOSTED_EVENT_CONSOLE_RX，Guest 唤醒 khvcd。字节通过 Guest ABI 38 非阻塞读取，0 表示队列空，1 到 256 表示一个字节加一。诊断 ledger 不记录输入字节。VMM 的标准输出应持续可写，输出阻塞时读盘也可能延迟。
- 终止时可继续读剩余输出，然后 poll 返回 HUP。管理状态和退出原因通过 HKVM_STATUS 读取。一次运行后先释放并重新 stage，或卸载再加载。

## 验证

make check 在 vmm 目录下运行无设备测试。test-virtio-device.c 在专用测试 VM 完成 linux boot dry 后运行，检查旧协议拒绝、重复应答、重置和过期 DMA。它会独占并重置测试 VM。

    cc -O2 -static vmm/test-virtio-device.c vmm/net.c -o test-virtio-device
    ./test-virtio-device

## Hosted Ethernet

执行 `make -B -C vmm SLIRP=1 LDFLAGS=-static check` 编译带网络的 VMM。需要 ARM64 libslirp 4.7、glib-2.0 和 pcre2-8 的开发头文件及静态库。默认构建不依赖这些库。网络测试覆盖帧长度、ARP 和重置后的代次检查。

使用配套的 Guest、KO 和 VMM。启动前在 Android 的 hl/machine 目录执行以下命令，选择 DHCP 下发的 IPv4 DNS 服务器。示例使用公共 DNS，按当地网络情况选择可达的地址。删除 net.dns 即可在下次启动关闭网卡。

    echo 223.5.5.5 >net.dns
    ./hosted start
    ./hosted console

也可以直接执行 `./hosted run --firmware input --dns 223.5.5.5 --disk IMAGE`。VMM 在 RUN 前提交 HIO_VIO_ATTACH。无网络后端时 Guest 不注册网卡。已有 Arch 镜像由 systemd-networkd 管理 eth0，DHCP 分配 10.0.2.15/24，网关为 10.0.2.2。使用 `ip route`、`getent ahostsv4 mirror.archlinuxarm.org` 和 `pacman -S fastfetch` 检查路由、解析和包下载。使用临时 overlay 时重启会丢失安装结果。

Guest 使用 virtio-net 的 RX 和 TX 队列。VMM 直接在队列和 libslirp 之间转发以太帧，MTU 为 1500。重置时设备代次改变，VMM 重建 libslirp 实例。VMM 只启用 IPv4 出站用户态网络，关闭宿主回环映射，不创建 TAP 或端口转发。DNS 查询发给指定服务器。网络使用 VMM 进程的联网权限，当前平台只运行可信 Guest。

## Hosted VirtIO

使用包含补丁 0036 的 Guest 和配套 KO。磁盘通过 Linux virtio-blk 驱动注册为 /dev/vda。指定 --dns 并使用 SLIRP=1 构建时，网卡同时使用 virtio-net。默认的 SquashFS 仍使用临时 overlay，关机后丢失写入。

    ./hosted run --firmware input --dns 223.5.5.5 --disk IMAGE

磁盘和网卡固定使用 VirtIO。通过 machine/vmm.log 查看设备代次、协商特性和整次运行累计完成的请求数。Guest 内可检查 /sys/bus/virtio/devices 和 /sys/class/net/eth0/device/driver。

可写盘支持 DISCARD 和 WRITE_ZEROES，单次各限一个范围，最大 1 MiB。可在 Guest 内用 `lsblk -D` 检查丢弃上限，按需用 `fstrim -v /` 通知宿主回收空闲块。实际释放量取决于宿主文件系统的打洞能力。写零请求始终保证读回零值。只读底盘不通告这两个功能。网卡通过 VIRTIO_NET_F_MTU 通告 1500 字节。

[设备状态、内存访问边界和测试说明](../docs/HOSTED-VIRTIO.md)

## 持久化根盘

使用内建 ext4 和新版 initramfs 的 Guest。首次创建时在 Linux 构建环境以 root 执行

    vmm/make-ext4-root rootfs.squashfs rootfs.ext4 4096

容量单位为 MiB。工具使用 unsquashfs、mkfs.ext4 和 e2fsck 创建稀疏镜像，拒绝覆盖已有文件。镜像只包含原始系统盘中的内容。

关机后将镜像放到 Android 的 `/data/local/tmp/hl/rootfs.ext4`，权限设为 0600。在 hl 目录执行 `touch machine/persistent` 启用，然后在 machine 目录运行 `./hosted start`。启动后用 `findmnt /` 确认根盘是可写的 ext4。可写镜像不加入静态 checksums。保留原有 rootfs.squashfs，关机后移除 persistent 标记即可切回只读盘，ext4 文件仍保留。仅在 Guest 关机且 VMM 退出后复制或检查可写镜像。

直接启动 VMM 时执行 `./hosted run --firmware input --writable --disk /path/to/rootfs.ext4`。

### 终端磁盘库

在模块的 `/data/adb/hosted/machine` 目录运行。进入菜单 **4 → 7**，按提示输入副本名称和源文件的绝对路径。也可使用以下命令。

```sh
./hosted disk import arch /sdcard/Download/arch.qcow2
./hosted disk list
./hosted disk use arch
./hosted
```

使用主菜单 1 启动。磁盘库选择跨终端会话保存，WebUI 继续使用原配置。关机后运行 `./hosted disk default` 恢复默认盘，`./hosted disk delete arch confirm` 永久删除未选中的私有副本。默认盘的扩容和备份不作用于磁盘库。

源文件须为可信、离线的 ARM64 Linux 整盘 ext4，支持 raw 和独立、无加密、无内部快照的普通 QCOW2 v2/v3，虚拟容量上限 128 GiB。支持 zlib 压缩簇。QCOW2 可带标准 512 字节扇区 GPT，要求仅有一个 Linux filesystem 类型的 ext4 分区。当根分区是第 1 项时，VirtIO 提供完整 GPT 磁盘，Hosted initramfs 从 vda1 挂载根目录，其他分区由发行版挂载。其他根分区编号沿用旧行为，只向 Guest 提供根分区。暂不支持后备链或扩展 L2。导入至 `../disks/`，同名拒绝覆盖。QCOW2 副本重排为 64 KiB 簇的 v3 镜像，映射固定，宿主稀疏文件按写入分配空间。外部工具重排过的副本需重新导入。原始镜像和默认盘保持独立。

### Ubuntu 官方原盘验收

从 [Ubuntu Noble 官方目录](https://cloud-images.ubuntu.com/noble/current/) 下载 `noble-server-cloudimg-arm64.img`，对照同一批次的 SHA256SUMS 校验。使用更新后的配套 KO、Hosted 内核和 VMM。在手机上手动加载 KO 后，从 machine 目录执行

```sh
./hosted disk import noble /sdcard/Download/noble-server-cloudimg-arm64.img
./hosted disk use noble
./hosted
```

在菜单里启用网络，选择启动并进入串口。使用全新导入的副本，不改 fstab、账户和服务，不注入启动脚本。导入重排 QCOW2 容器，保留磁盘扇区内容。首次开机后发行版本身会写入副本。

验收时记录 vda1、vda15、vda16，确认 /boot 和 /boot/efi 挂载成功、multi-user.target 到达、hvc0 显示登录提示，另查 FAILED 和超时。官方云镜像需要独立的账户配置，看到登录提示不代表已经验证交互登录。此流程使用 Hosted 内核和 initramfs，不执行镜像自带的 EFI 引导器和 Ubuntu 内核。

### Ubuntu 重启回归（改盘，仅用于自动化测试）

用 Ubuntu Noble ARM64 官方 cloud image 测试。先按 Ubuntu 发布的 SHA256SUMS 校验源文件。Linux 构建机需有 qemu-img、Python 3 和 e2fsprogs。从仓库根目录运行：

```sh
sh scripts/prepare-ubuntu-test.sh noble-server-cloudimg-arm64.img ubuntu-test
```

脚本只生成一次性测试盘。它提取根分区，移除独立启动分区挂载，禁用 cloud-init、multipath、Snap 和等待网络的服务，加入自动回归服务。不要将此镜像作为日常系统。导入 ubuntu-test/reboot-test.qcow2 后启动，预期串口依次出现 UBUNTU-FIRST-BOOT、重启、UBUNTU-REBOOT-PASS，随后自动关机。再次测试请重新导入干净副本。

Guest 发起 HOSTED_STOP_REBOOT 时，KO 在同一 VMM 会话内重置设备、重建内存并重新进入客体。HOSTED_STOP_POWEROFF 不触发重启。
