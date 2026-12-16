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

reset 异步接受，在同一 VMM 内重新加载内存。stop 终止 Guest 并卸载模块。磁盘只读，overlay 中的修改随重置或停止丢失。Android 结束 VMM 进程也会请求停止 Guest。控制台日志占用宿主磁盘，当前适合短期调试。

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
