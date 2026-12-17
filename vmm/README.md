# Hosted VMM 第一版设备通道

支持可信 ARM64 EL1 单 Guest、单 vCPU。CPU0 工作线程保存执行现场。Android 拥有物理中断、定时器和调度权。Guest 与宿主共享 EL1，错误的 Guest 可以使手机失去响应。只在已验证的测试宿主上使用配对的 KO、Guest 和根文件系统。

## Termux

手机上的新入口为 /data/local/tmp/hl/m，原来的 h 命令仍走整盘上传。两者共用一个模块名，切换入口前先用原入口 stop。执行 tsu 后运行

    cd /data/local/tmp/hl
    sh m start
    sh m console

看到 login 提示后使用 Guest 自己的账户。输入按字节转发，由 Guest 的终端驱动负责回显、退格和口令隐藏。Termux 输入法尚未提交的候选文字不会传给 Guest。方向键等转义序列原样传递。

在空行输入 .exit 并回车，或按 Ctrl-]，可以离开控制台，Guest 继续运行。行首与 .exit 匹配的前缀暂留本地，不显示。一旦不匹配便转发，例如 ./ 和 .profile。若要单独发送整行，仍可使用 sh m send。

console 文件由 root 读写，保留本次启动的 Guest 输出，下次 start 时截断。不要把口令作为命令行参数。回到 Android 后可以使用

    sh m status
    sh m log
    sh m reset
    sh m stop

reset 异步接受，在同一 VMM 内重新加载内存。stop 终止 Guest 并卸载模块。这两种操作都可能丢失 Guest 尚未下发的写入。使用可写盘时，先在 Guest 内执行 `systemctl poweroff`，等它关机后再从 Android 执行 `sh m stop` 卸载模块。Android 结束 VMM 进程也会请求停止 Guest。控制台日志占用宿主磁盘，当前适合短期调试。

## 从源代码构建

在 ARM64 Linux 上执行 make -B -C vmm LDFLAGS=-static check。按 docs/LOCAL-KO-BUILD.md 为 GitHub Actions 49910963617 的 Guest 生成配套 KO。验证固件摘要后，依次拼接 Image、System.map 和 guest.dtb 生成 input。Android 脚本使用 root 私有的 /data/local/tmp/hl/machine 目录和上级的 rootfs.squashfs。machine 下放 hosted、input、hosted_guest.ko、kernel 和 checksums。kernel 记录已验证的宿主 uname -r，checksums 覆盖前三个文件及 ../rootfs.squashfs。使用脚本前确保 hosted 可执行。

也可以先加载不预留 rootfs_bytes 的 KO，从 sysfs 上传并 stage 固件，再执行 ./hosted machine /path/to/rootfs.squashfs。VMM 完成 populate 和 linux boot dry 后，使用控制序列号提交运行请求。标准输入输出连接 hvc0。独立的 ./hosted status、stop、reset 仍可用。

## 运行边界

参考 Linux 6.1 virt/kvm/kvm_main.c 的 vCPU 文件、KVM_RUN 用户态退出及阻塞唤醒流程。当前 VM 的生命周期仍由模块管理。/dev/hosted-vcpu 是单实例独占的 misc 设备，采用 poll、read、write，帧格式见 abi/hosted-io.h。不兼容 KVM ioctl。只读盘同步等待期间，工作线程保留切换栈，不支持跨线程恢复或迁移。

- HIO_RUN 只接受刚通过启动预演的 VM 和匹配的控制序列。每次打开只能启动一次。旧 sysfs 路径保留。
- HIO_READ 携带请求编号和 4 KiB 块号。VMM 用 pread 读取普通文件，最后不足一块的部分补零，返回 HIO_DATA 或 HIO_ERROR。KO 校验编号、长度、块号和当前状态。用户态看不到 Guest 内存地址。
- 同时最多一个请求。工作线程仅在可调度的宿主上下文等待，应答、控制请求或 5 秒超时结束等待。停止和重置先处理退出，超时作为设备失败返回 Guest。最后一个 VMM 文件引用关闭会请求停止。无法保证收回不再执行 hostcall 或 IRQ 交接的 CPU。
- HIO_TX 和 HIO_RX 使用 64 KiB 输出队列及 4 KiB 输入队列。输出拥塞允许丢弃并在结束时报告，输入空间不足时返回 EAGAIN。接收队列有新数据时唤醒空闲 vCPU。IDLE 或 EVENT_POLL 返回 HOSTED_EVENT_CONSOLE_RX，Guest 唤醒 khvcd。字节通过 Guest ABI 38 非阻塞读取，0 表示队列空，1 到 256 表示一个字节加一。诊断 ledger 不记录输入字节。VMM 的标准输出应持续可写，输出阻塞时读盘也可能延迟。
- 终止时可继续读剩余输出，然后 poll 返回 HUP。管理状态、退出原因和当前磁盘容量通过 sysfs 读取。一次运行后先释放并重新 stage，或卸载再加载。

## 验证

make check 在 vmm 目录下运行无设备测试。test-device.c 要求真机已经完成 linux boot dry，且使用 4 KiB 对齐的只读镜像。它主动启动、重置和断开 vCPU，普通构建不会执行它。用静态 ARM64 编译器构建后在测试机上执行 ./test-device ../rootfs.squashfs。

## Hosted Ethernet

执行 `make -B -C vmm SLIRP=1 LDFLAGS=-static check` 编译带网络的 VMM。需要 ARM64 libslirp 4.7、glib-2.0 和 pcre2-8 的开发头文件及静态库。默认构建不依赖这些库。网络测试覆盖帧长度、ARP 和重置后的代次检查。

使用配套的 Guest、KO 和 VMM。启动前在 Android 的 hl 目录执行以下命令，选择 DHCP 下发的 IPv4 DNS 服务器。示例使用公共 DNS，按当地网络情况选择可达的地址。删除 machine/net.dns 且不设置 HOSTED_DNS 即可在下次启动关闭网卡。

    echo 223.5.5.5 >machine/net.dns
    sh m start
    sh m console

也可以直接执行 `HOSTED_DNS=223.5.5.5 ./hosted machine IMAGE`。VMM 在 RUN 前提交 HIO_NET_ATTACH。无网络后端时 Guest 不注册网卡。已有 Arch 镜像由 systemd-networkd 管理 eth0，DHCP 分配 10.0.2.15/24，网关为 10.0.2.2。使用 `ip route`、`getent ahostsv4 mirror.archlinuxarm.org` 和 `pacman -S fastfetch` 检查路由、解析和包下载。重启 Guest 会丢弃 overlay 中的安装结果。

Guest 每次用一个页对齐的客体物理页传递一帧，MTU 为 1500。KO 校验地址归属和长度，收发队列各 64 KiB，满时丢帧。收包事件唤醒 Guest 工作队列。重置会清空队列并改变帧代次，用户态随之重建 libslirp 实例。VMM 只启用 IPv4 出站用户态网络，关闭宿主回环映射，不创建 TAP 或端口转发。DNS 查询发给指定服务器。网络使用 VMM 进程的联网权限，当前平台只运行可信 Guest。

## Hosted VirtIO

使用包含补丁 0036 的 Guest 和配套 KO。设置 `HOSTED_VIRTIO=1` 时，磁盘通过 Linux virtio-blk 驱动注册为 /dev/vda。设置 HOSTED_DNS 并使用 SLIRP=1 构建时，网卡同时使用 virtio-net。默认的 SquashFS 仍使用临时 overlay，关机后丢失写入。

    HOSTED_VIRTIO=1 HOSTED_DNS=223.5.5.5 ./hosted machine IMAGE

在 Android 的 hl 目录下，`touch machine/virtio` 使后续 `sh m start` 启用新传输。单次使用 `HOSTED_VIRTIO=0 sh m start` 可回归旧设备。两种启动均须先关闭已有 Guest。通过 machine/vmm.log 查看设备代次、协商特性和退出时完成的请求数。Guest 内可检查 /sys/bus/virtio/devices 和 /sys/class/net/eth0/device/driver。

[设备状态、内存访问边界和测试说明](../docs/HOSTED-VIRTIO.md)

## 持久化根盘

使用内建 ext4 和新版 initramfs 的 Guest。首次创建时在 Linux 构建环境以 root 执行

    vmm/make-ext4-root rootfs.squashfs rootfs.ext4 4096

容量单位为 MiB。工具使用 unsquashfs、mkfs.ext4 和 e2fsck 创建稀疏镜像，拒绝覆盖已有文件。镜像只包含原始系统盘中的内容。

关机后将镜像放到 Android 的 `/data/local/tmp/hl/rootfs.ext4`，权限设为 0600。在 hl 目录执行 `touch machine/persistent` 启用，然后正常 `sh m start`。启动后用 `findmnt /` 确认根盘是可写的 ext4。可写镜像不加入静态 checksums。保留原有 rootfs.squashfs，关机后移除 persistent 标记即可切回只读盘，ext4 文件仍保留。仅在 Guest 关机且 VMM 退出后复制或检查可写镜像。

直接启动 VMM 时执行 `HOSTED_VIRTIO=1 HOSTED_DISK_RW=1 ./hosted machine /path/to/rootfs.ext4`。
