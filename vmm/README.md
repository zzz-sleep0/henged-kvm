# Hosted VMM 与 VirtIO 设备

支持可信 ARM64 EL1 单 Guest、1–8 个 vCPU。各 vCPU 工作线程保存执行现场。Android 拥有物理中断、定时器和调度权。Guest 与宿主共享 EL1，错误的 Guest 可以使手机失去响应。只在已验证的测试宿主上使用配对的 KO、Guest 和根文件系统。

## Termux

在 Termux 执行 `hosted`。启动虚拟机时按需加载 KO，后台实例退出时自动卸载。

首页显示后端状态以及活跃实例的 vCPU、内存和绑核。本目录启动的后台实例还会在持锁的 `pid` 文件中记录名称、磁盘、网络和图形配置。旧版只有 PID 的实例或外部实例显示为「未知」。选择「接管未知虚拟机」可以连接本地串口、二次确认强制关机，或将完整的本地启动记录导入新名称。导入引用原盘，当前会话仍按原身份运行。外部实例没有共享串口和磁盘记录时只支持请求关机。

首页按最近成功启动时间排列虚拟机。新建虚拟机或磁盘可通过 curl 从 LXC Images 下载 ARM64 rootfs 并核对 SHA-256，或输入绝对路径导入 rootfs 压缩包、整盘 ext4。启动只使用私有副本，导入后可单独确认删除外部源文件。LXC 容器镜像可能缺少虚拟机启动或串口登录所需的服务。用 ↑ ↓ 选择，Enter 打开，Esc 返回上一级，Ctrl+C 回首页。首页选择「退出 Hosted」退出，后台客体继续运行。串口中按键交给客体，单独输入 `.exit` 返回。

进入虚拟机后可管理硬件、启动参数和磁盘。离开有更改的配置页时，用 ← → 选择保存、放弃或取消，按 Enter 确认。磁盘导入、删除和密码更新是独立操作，放弃配置不会撤销这些操作。

「修改登录密码」适用于已关机且未挂载的私有可写 ext4 整盘。输入已有用户名和两次新密码，会解除该账户的密码锁定。需要容纳临时稀疏副本的空间，共用此盘的虚拟机都会受影响。

以下数字路径用于 `TERM=dumb ./hosted menu` 兼容模式。

| 按键 | 功能 |
|---|---|
| 1 | 关机时选择后台启动或启动并进入串口。运行时可进入串口关机、重置或强制停止 |
| 2 | 连接 hvc0，单独输入 `.exit` 返回菜单 |
| 3 | 核数、绑核、内存、网络和 Linux 直接启动设置 |
| 4 | 切换临时或持久盘，导入、创建、管理和导出磁盘 |
| 5 | 保存当前配置，默认配置可另存为命名虚拟机 |
| 7 | 返回虚拟机列表 |
| 6 | 查看状态与日志，校验发行包，进入高级操作和帮助 |

### Linux 直接启动

| 菜单 | 操作 |
|---|---|
| 4 → 3 | 输入名称和源文件绝对路径，导入 raw ext4 或 SquashFS 到私有目录。确认后选为终端启动盘。 |
| 3 → 6 | 配套内核、内置 /init、磁盘 initramfs 与追加启动参数。 |

**4 → 4** 建盘时选 **1** 可重设已有用户密码（包括解除 root 密码锁定）或创建普通用户，选 **2** 保持原账户。只在本机隐藏提示下输入密码，仅修改新盘，发行版登录策略仍然有效。

关机并确认镜像未挂载后，选 **4 → 5** 输入目标总容量（整数 GiB）。稀疏扩容需要容纳数据副本和文件系统元数据，后续写入也会消耗宿主空间。**4 → 6** 可查看实占及管理当前盘的备份。默认盘使用 `../rootfs.ext4.bak`，磁盘库使用 `../disks/.bak.磁盘名`。扩容成功或手动备份成功会替换旧备份。恢复会丢弃备份后的修改。启动验证后，关机并选 **4 → 6 → 3** 可删除备份。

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

在 ARM64 Linux 上执行 make -B -C vmm LDFLAGS=-static check。按 docs/LOCAL-KO-BUILD.md 独立编译宿主 KO。验证固件摘要后，依次拼接 Image、System.map 和 guest.dtb 生成 input。后台启动使用 root 私有的 /data/local/tmp/hl/machine 目录和上级的 rootfs.squashfs。machine 下放 hosted、input、hosted_guest.ko 和 kernel。显式核验发行包时另需 checksums。kernel 记录配套 KMI 或宿主完整的 uname -r，checksums 覆盖前四个文件及 ../rootfs.squashfs。安装 libcrypt-dev、libssl-dev、libext2fs-dev 和 comerr-dev 以编译 SHA-256 校验和磁盘启动支持。确保 hosted 可执行。

加载配套 KO 后可直接执行 `./hosted run --firmware input --disk ../rootfs.squashfs --cpus 3 --pin 6,2,4`。标准输入输出连接 hvc0。用 `./hosted --help` 查看命令。默认 512 MiB、8 核、只读盘、无网卡。

`./hosted start` 同样接受 `--memory MiB`、`--cpus N` 和 `--pin LIST`。内存范围为 160–4096 MiB。Guest RAM 索引按 4 GiB 上限构建，实际可用容量仍受宿主页分配、Android 内存压力和设备策略影响。只指定列表时按列表长度启动，只指定核数时从宿主 CPU 0 顺序分配。列表按 vCPU 编号排列，要求宿主核在线且互不重复。客体通过 maxcpus 限制启动核数，设备树仍描述八个可能的 CPU。运行中不支持改绑或热插拔。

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

### 磁盘库与命名虚拟机

从 Termux 后端的 `/data/local/hosted-linux/machine` 或独立运行包的 machine 目录执行。使用可信的 ARM64 系统，先关机、卸载镜像。选择以下一种来源，名称不可重复。

```sh
./hosted disk import debian /sdcard/Download/debian.ext4
./hosted disk import base /sdcard/Download/rootfs.squashfs
./hosted disk rootfs arch /sdcard/Download/arch-rootfs.tar.gz 4096
```

- **4 → 3** 从任意可读的绝对路径复制普通文件到 `../disks/`。整盘 raw ext4 使用持久写入，SquashFS 使用只读底盘和临时写入层。拒绝新导入 QCOW2。旧版 Hosted 线性副本仍可使用和导出。
- **4 → 4** 把 tar、tar.gz、tar.xz、tar.zst 或 tar.bz2 解包到私有临时目录，用宿主的 `mke2fs -d` 创建稀疏 ext4。容量为 64–131072 MiB。需要同时容纳解包文件和镜像实占空间。压缩包顶层应直接包含 etc、usr 等目录。账户设置要求标准 passwd 和 shadow 文件。新用户拥有独立主目录，使用 /bin/sh。不会修改 fstab 或安装 init。
- **4 → 10** 按名称删除磁盘库中的副本。确认前显示容量和实占。先切换启动盘并保存所有引用它的虚拟机配置。默认盘和外部原文件不在删除范围内。
- **4 → 8** 从磁盘名、绝对路径或当前盘导出未压缩的 tar。只导出根文件系统，不含独立分区、RAM 写入层、虚拟机配置及磁盘布局。支持 ext4、SquashFS 和旧版线性盘中的单一 Linux 根分区。请先正常关机，需要回放日志的 ext4 会被拒绝。保留常规权限、数字属主、软硬链接，暂不迁移扩展属性（含文件 capabilities）、ACL 和套接字。请保留原盘备份。
- **5** 将当前磁盘路径、读写模式、CPU、绑核、内存、DNS、启动固件选项及启动参数保存到 `../vms/<名称>/config`。先用 **4 → 7** 选盘，再用 **3** 和 **4** 配置。所有虚拟机共享默认的 Hosted 内核。
- 首页 **2** 打开已保存的虚拟机。旧版平铺配置在首次保存时迁入同名目录。命名虚拟机选盘不改变默认配置的 `../disks/.selected`。按 **7** 返回列表，未保存修改会丢失。列表 **4** 仅删除配置。一次只能运行一台，串口与电源操作作用于实际运行中的实例。多份配置若引用同一磁盘会共享写入，独立系统请分别导入。

```sh
./hosted disk list
./hosted disk use arch
./hosted vm create work
./hosted vm list
./hosted vm show work
./hosted vm start work
./hosted console
# 在客体内正常关机，等待 VMM 退出
./hosted disk export arch /sdcard/Download/work.tar
```

CLI 创建时使用当前选盘与默认设置。`hosted vm start 名称` 按需加载 KO。用 `./hosted vm delete work confirm` 删除配置，`./hosted disk default` 取消库选盘。只有未选中且无配置引用的磁盘才能用 `./hosted disk delete arch confirm` 删除。菜单中的扩容、备份与恢复跟随当前虚拟机选盘。共享同一镜像的虚拟机会一起受到影响。磁盘库备份保存在同目录的 `.bak.磁盘名`，删盘前需先处理备份。独立命令 `disk-grow` 和 `disk-backup` 使用磁盘库当前选盘，未选盘时使用 `../rootfs.ext4`。

### Ubuntu 重启回归（改盘，仅用于自动化测试）

用 Ubuntu Noble ARM64 官方 cloud image 测试。先按 Ubuntu 发布的 SHA256SUMS 校验源文件。Linux 构建机需有 qemu-img、Python 3 和 e2fsprogs。从仓库根目录运行：

```sh
sh scripts/prepare-ubuntu-test.sh noble-server-cloudimg-arm64.img ubuntu-test
```

脚本只生成一次性测试盘。它提取根分区，移除独立启动分区挂载，禁用 cloud-init、multipath、Snap 和等待网络的服务，加入自动回归服务。不要将此镜像作为日常系统。导入 ubuntu-test/reboot-test.ext4 后启动，预期串口依次出现 UBUNTU-FIRST-BOOT、重启、UBUNTU-REBOOT-PASS，随后自动关机。再次测试请重新导入干净副本。

Guest 发起 HOSTED_STOP_REBOOT 时，KO 在同一 VMM 会话内重置设备、重建内存并重新进入客体。HOSTED_STOP_POWEROFF 不触发重启。
