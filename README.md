# henged-kvm · Sparse-Henge

**如果 Android 和虚拟机里的 Linux 都运行在物理 EL1，客体执行一条写页表寄存器的指令时，谁来接管？**

Sparse-Henge 是面向 ARM64 的实验性同级虚拟化引擎。原版 QEMU 通过 `/dev/kvm` 创建虚拟机，加载 EDK2 和磁盘，模拟设备。内核模块 `el1kvm.ko` 实现部分 KVM UAPI，让固件和客体内核在物理 EL1 执行，客体应用在 EL0 执行。整个过程无需占用 EL2。

[架构与同级虚拟化原理](ARCHITECTURE.zh-CN.md) · [与 ARM64 KVM 的差距](KVM-GAPS.zh-CN.md) · [源码与测试](el1kvm/) · [早期原型与参考后端](RESEARCH.zh-CN.md)

> **仅供可信客体实验。** 宿主和客体共享特权级，隔离依赖指令识别、影子页表和异常接管。当前实现尚未建立与硬件 EL2 等同的隔离保证。内核模块出错可能使宿主崩溃。请使用可恢复的测试设备。

## 一页代码，两个视图

客体内核既能执行一页代码，也能把同一页当作数据读取。若直接改写原页，客体校验代码时就会读到虚拟化引擎留下的改动。

Sparse-Henge 用**幽灵内存**保留客体可见的原始字节，按需建立执行副本。普通指令沿用原始编码，需要接管的操作在副本中改写。CPU 取指、客体读取自身代码、修改后重新执行，分别经过不同的路径。

```text
原版 QEMU   virt / GICv2 / VirtIO / EDK2 / qcow2
    │
    └── /dev/kvm → KVM_RUN → vCPU
                               ├── 影子页表与幽灵内存
                               ├── EL1 执行窗口与私有异常向量
                               └── 异常注入、定时器与设备退出
```

一次 `KVM_RUN` 可以从 [run.c](el1kvm/run.c) 读起。映射和执行副本由 [shadow.c](el1kvm/shadow.c) 管理，[entry.S](el1kvm/entry.S) 切换上下文，[el1.c](el1kvm/el1.c) 处理退出，[traps.c](el1kvm/traps.c) 维护虚拟系统寄存器语义。

## 真机上走到了哪一步

以下记录来自 Android 14、Linux 6.1 ARM64 手机和原版 QEMU 11.1.4。各行使用不同的负载，vCPU 数量表示相应测试的配置。

| 负载 | 观测结果 |
| --- | --- |
| [Debian ARM64，单核](docs/2026-12-26-distro/README.zh-CN.md) | 从 EDK2 和 qcow2 启动，验证用户空间、持久化与关机路径。 |
| [Linux 与 BusyBox，双核](docs/2026-12-26-smp/README.zh-CN.md) | 两颗物理核上的客体执行窗口出现重叠，Linux 启动两个 CPU 并运行 PID 1。 |
| [四核与八核专项](el1kvm/tests/check_smp.py) | 覆盖原子递增、核间中断、页表失效和次级核启停。 |
| [Ubuntu Server 24.04，四核](el1kvm/tests/check_ubuntu.py) | 验证 DHCP、TFTP 和重启后的磁盘标记，曾出现 `/boot/efi` 挂载超时和紧急模式。 |
| [Ubuntu Desktop 26.04.1，八核配置](examples/ubuntu-desktop/) | VNC 可见 EDK2 和 GRUB。Linux 7.0.0-30-generic 在启动核读取 `AIDR_EL1` 时触发 panic，尚未进入图形安装器。 |

原生后端当前要求 4 KiB 宿主页和 39 位宿主虚拟地址配置。每个 VM 最多 8 个 vCPU、8 个内存槽，支持 40 位 IPA。中断控制器由 QEMU 提供，使用 GICv2。默认原生后端不会自动切换到参考解释器。

## 从源码开始

在 ARM64 环境中准备 Python 3.11 或更高版本、GNU Make、Clang、LLVM 工具和 ARM64 KVM UAPI 头文件。模块构建还需要与目标机匹配且可用于外部模块的内核构建目录。仓库不附带 DDK、固件和磁盘镜像。

```sh
# 仓库根目录。离线验证不打开 /dev/kvm。
make check

# 指向已准备好的内核构建目录，以下为示例路径。
export KDIR=/absolute/path/to/android14-6.1
make check-kernel
make modules
```

- `make check` 核对实验指令、ABI 和参考模型。提供 DDK 导出头后还会检查 4、16、64 KiB 模拟页大小。
- `make check-kernel` 在临时目录构建 EL1 和参考后端，核对 ABI、链接符号和入口页布局。
- `make modules` 按默认配置生成 `el1kvm/el1kvm.ko`。以上命令均不装卸模块。

模块占用 `/dev/kvm`，不能和另一个同名设备同时注册。运行者需要 `CAP_SYS_ADMIN`。在已经加载匹配模块的测试机上，可用 `make -C el1kvm check-device-functional` 检查设备路径。详见 [EL1 测试入口](el1kvm/Makefile)。

## 实验记录

- [时钟读取](docs/2026-12-26-counter/README.zh-CN.md)和[间接分支](docs/2026-12-26-branch/README.zh-CN.md)记录单项优化与整机启动时间之间的差异。
- [中断与内存](docs/2026-12-26-irq/README.zh-CN.md)记录忙核通知、脏页跟踪和高地址 RAM 的实测。
- [早期实验](experiments/)保留从用户态原型到内核执行、幽灵内存和 MMIO 的演进过程。主线代码在 [el1kvm](el1kvm/)。

## 许可与致谢

源文件的许可标记见各文件头，GPLv2 正文见 [COPYING](COPYING)。[el1kvm/kr](el1kvm/kr/) 包含 dere3046 的 [KallRecon](https://github.com/Dere3046/KallRecon) 代码，保留原作者署名和许可标记。
