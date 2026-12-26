# 用原版 Ubuntu ARM64 ISO 复现图形启动

这是当前兼容性问题的复现配置。已看到固件与 GRUB。Linux 7.0.0-30-generic 读取 `AIDR_EL1` 时发生未定义指令异常。内核 panic 之后，QMP 仍可能报告 `running`，VNC 则显示 `Display output is not active`。细节见[架构文档](../../ARCHITECTURE.zh-CN.md)。

在已加载项目模块、能访问 `/dev/kvm` 的 ARM64 测试机上，准备 QEMU、EDK2 和可信 ISO。脚本使用当前目录保存虚拟机状态。请在私有空目录中操作，以下示例新建一块空盘。

```sh
# 从仓库根目录开始
scripts="$PWD/examples/ubuntu-desktop"
mkdir -m 700 ubuntu-vm && cd ubuntu-vm || exit 1
export ISO=/absolute/path/to/ubuntu-26.04.1-desktop-arm64.iso
qemu-img create -f qcow2 disk.qcow2 64G
sh "$scripts/start.sh" install
python3 "$scripts/status.py"
```

- 使用 8 个 vCPU、6 GiB RAM、用户态 GICv2、VirtIO GPU、USB 键盘和平板、IPv4 NAT。光盘只读，系统盘直接读写。`DISK` 可指定已有的 qcow2，安装时格式化会覆盖盘内数据。
- `QEMU` 可指定模拟器路径，`FIRMWARE_DIR` 可指定包含 `edk2-aarch64-code.fd` 和 `edk2-arm-vars.fd` 的目录。脚本使用独立的 `vars.fd`。
- VNC 监听 `127.0.0.1:5900`，无密码，允许本机客户端输入。请勿转发给不受信任的客户端。`*.uart` 保存串口输出，`python3 "$scripts/status.py" screen` 保存当前帧。
- 虚拟机完全关机后，使用 `sh "$scripts/start.sh" disk` 从系统盘启动，不挂载安装光盘。
