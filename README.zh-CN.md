# henged-kvm

[English](README.md) · 简体中文

## vTEE v10 · 事件模型

当前开发聚焦于 [vTEE 独立组件](tests/vtee/README.md)。它以显式事件驱动虚拟状态，覆盖时间、中断、控制台、设备权限、每组最多 8 个逻辑端点和异常组退役。模型独立编译，不依赖仓库原有执行器。v10 是模型版本号。

运行 `make -C tests/vtee CC=clang check` 即可在用户态测试。QMP 联调另用无磁盘 QEMU TCG 实例。当前未验证原生客体执行或硬件强制隔离。

[设计理念、架构演进与验证](docs/VTEE-ARCHITECTURE.zh-CN.md) · [Hosted Linux 42 份补丁审计](docs/VTEE-HOSTED-AUDIT.zh-CN.md)

## 历史内核后端

在没有可用 EL2/KVM 的 ARM64 Android 测试设备上，使用原版 QEMU、EDK2 和未打补丁的 AArch64 客体。内核模块 henged_kvm.ko 注册标准 /dev/kvm，提供一部分 ARM64 KVM 接口。QEMU 负责 RAM、固件、磁盘、网络和串口。Henge 预译入口，并在取指时继续翻译随后加载的代码。

**只在测试设备上运行可信镜像。** 当前是软件执行器，QMP 显示 KVM enabled 只说明 QEMU 已使用模块接口。单 vCPU、4 KiB 页、部分 A64 和 FP/SIMD 指令，性能与硬件虚拟化差异很大。没有任意客体安全隔离保证。详见[隔离责任和验收](docs/KVM-STATE.zh-CN.md)。

[移植进度与真机验收](docs/PORT-STATUS.zh-CN.md)

## 构建和验证

需要配置好的 ARM64 GKI 构建目录，含匹配的 Module.symvers 和 LLVM 工具链。按宿主 KMI 选择 android14-6.1 或 android15-6.6，客体内核版本独立。发布工作流中的两个 DDK 已按 digest 固定。不要强制加载不匹配的模块。

```sh
make CC=clang check efi
make check-unicorn
make ko KDIR=/path/to/gki-output KMI=android14-6.1
make -C loader/ko-hosted verify-prebuilt KDIR=/path/to/gki-output KMI=android14-6.1
```

普通环境下的 make check 不访问设备。make check-unicorn 需要 Unicorn C 开发库。构建双 KMI 安装包可用 make termux KO61=/path/61.ko KO66=/path/66.ko。包中只有两个模块和 henged-kvm ko-path 选择器。旧版本的合作式客体、私有设备接口、自研 VMM 和管理命令已移除。tests/offline 下的设备模型仅用于测试。

## 从 Alpine ARM64 系统盘启动

[LXC 镜像说明](docs/ALPINE-QCOW2.md)包含原始盘下载、独立写入层、固件变量、交互串口和回归命令。QEMU 需要支持 KVM，另需 qemu-img、Python、curl 和 EDK2 的两份 64 MiB 固件。不要覆盖已有 /dev/kvm。模块要求 CAP_SYS_ADMIN 和创建 VM 的同一进程地址空间。设备上实际节点权限可能由 Android ueventd 设置。

## 其他测试

加载匹配模块后，make check-kvm 验证标准 KVM UAPI。make check-qemu IMAGE=/path/Image BIOS=/path/edk2 可通过直接加载和 EFI 测试盘分别运行测试 PID 1。若 Android GKI 关闭了 ACPI，额外设置 EFI_DTB=1。完整发行版检查使用 make check-lxc，见上述说明。

[Henge 来源和本地修改](loader/ko-hosted/henge/UPSTREAM) · [许可证](COPYING)
