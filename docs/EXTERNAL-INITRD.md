# 使用外部 initramfs

### 直接从 Ubuntu 磁盘启动

在 machine 目录手动加载配套 KO 后，首次导入磁盘。以后运行第二条命令即可，菜单选盘启动也会使用相同的检测逻辑。

```sh
./hosted disk import noble /sdcard/Download/noble-server-cloudimg-arm64.img
./hosted start-loaded --disk ../disks/noble --writable --memory 1536 --cpus 4 --dns 1.1.1.1
./hosted console
```

VMM 对可写磁盘自动查找 GPT XBOOTLDR 分区，通过静态链接的 libext2fs 只读解析该分区根目录的 /initrd.img，支持相对符号链接。适用于已导入的 Ubuntu Noble ARM64 QCOW2，要求第 1 分区是根文件系统。宿主无需挂载镜像。每次新启动重新读取，VMM 内部 reset 复用已上传的副本。没有该分区时使用内置 /init。存在该分区但读取失败时停止启动，避免悄悄切换启动方式。

`--initrd auto` 要求找到磁盘上的 initramfs，`--initrd none` 强制使用内置 /init。自动模式默认追加 `root=/dev/vda1 rw`，指定 `--append` 时请一并提供根设备。当前使用配套 Hosted 内核直接引导，不执行 UEFI 或 GRUB。构建 VMM 需要 libext2fs-dev 和 comerr-dev。

### 显式指定外部文件

在可信 Linux 构建机上，从同一份 Noble ARM64 官方镜像的第 16 分区（BOOT）取出 `initrd.img-*`。例如使用 libguestfs 的 guestfish 只读提取，文件名以实际版本为准。

```sh
guestfish --ro -a noble-server-cloudimg-arm64.img -m /dev/sda16 ls /
guestfish --ro -a noble-server-cloudimg-arm64.img -m /dev/sda16 \
  download /initrd.img-6.8.0-155-generic noble.initrd
```

将这两个文件复制到手机。手动加载配套 KO，进入 machine 目录，首次导入一个新副本后启动。

```sh
./hosted disk import noble /sdcard/Download/noble-server-cloudimg-arm64.img
./hosted start-loaded --cpus 4 --memory 1536 --dns 1.1.1.1 \
  --disk ../disks/noble --writable \
  --initrd /sdcard/Download/noble.initrd \
  --append 'root=LABEL=cloudimg-rootfs rw'
./hosted console
```

- `--disk` 覆盖本次启动的选盘，使用 VMM 已导入的磁盘。未指定 `--writable` 时只读。启动前确认该副本没有被挂载或在其他地方使用。
- `--initrd` 接受不超过 128 MiB 的普通文件。只使用可信来源的启动文件。预留足够的解压和用户空间内存。重启会从本次上传的副本重新填充 Guest RAM。
- `--append` 在平台参数后追加一行，最多 1023 字节。平台已有 `console=hvc0`。没有外部 initramfs 时默认运行 Hosted 内置的 /init。
- `--kernel Image` 可选，核对指定 Image 与当前 input 中的内核是否逐字节相同。KO 仍校验配套的 Image、System.map 和 DTB。Ubuntu 自带的 vmlinuz 和对应的 .ko 无法直接替换 Hosted 内核及其内建驱动。
- `run --firmware input`、`start` 和 `start-loaded` 均支持上述启动文件参数。外部 /init 的启动日志应包含 `Loading, please wait...`，若出现 `hosted guest initramfs shell running` 则执行的是内置 /init。

## 真机回归范围

使用 4079028 的 GitHub Actions 产物，Android 6.1 宿主，4 vCPU、1536 MiB。原版 Ubuntu 24.04.5 ARM64 镜像和独立 initramfs 的 SHA256 分别为

```text
988fa609ca9078ab9374d7574adb0c86ff108340a1afd24e1131018dcf9fb6c5  noble-server-cloudimg-arm64.img
3c2fa4715670ea9f84ac3064bbc74c1a5837a86acbcf76086abedd0ab17f5d80  initrd.img-6.8.0-155-generic
```

冷启动时确认原版 /init、卷标寻根、DHCP、/boot 和 /boot/efi 挂载、hvc0 登录提示。镜像没有预设可用的登录凭据，未测试账户登录。原版启动脚本提示缺少 fsck 和与 Hosted 内核对应的模块目录。systemd 还报告缺少 BPF/cgroup 防火墙能力。

一次性磁盘上执行 VMM 强制 reset 后，外部 /init 再次启动并到达多用户模式和登录提示，但 vda16 挂载出现错误 -4，随后 /boot 被卸载。此项仍待排查。使用持久盘时请在客体内正常关机，避免强制重置。
