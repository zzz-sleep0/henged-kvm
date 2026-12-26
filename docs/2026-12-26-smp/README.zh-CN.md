# 手机上的多 vCPU 验证

> 本文记录测试当时的版本和配置。当前进展见[项目首页](../../README.md)。原始日志、磁盘和本地构建目录未随源码分发。

2026 年 12 月 26 日。Android ARM64，宿主内核 `6.1.157-android14-11-o-g7cdd565ce1ed`，4 KiB 页。使用原版 QEMU 11.1.4 和默认 EL1 后端。实测模块 Build ID 为 `8786805122a66dd5841372005d4172949adc6cc2`。

## 复现

在 `el1kvm` 目录执行。前提是本地构建的 `el1kvm.ko` 已通过 `/dev/kvm` 提供服务，进程有 `CAP_SYS_ADMIN`，指定的宿主 CPU 在线且允许绑定。脚本核对已加载模块的 Build ID。测试不负责装卸模块。

```sh
make check-device-smp DEVICE_ARGS='--cpus 7 6 --control --linux-disk ../artifacts/sparse-henge-busybox.qcow2 --save-uart smp.uart'
make check-device-smp DEVICE_ARGS='--cpus 7 6 5 4'
make check-device-smp DEVICE_ARGS='--cpus 7 6 5 4 3 2 1 0'
make check-device-functional DEVICE_ARGS='--cpu 7'
python3 tests/check.py --sanitize --kernel
```

`--save-uart` 使用新文件名，保留已有日志。`--linux-disk` 检查本项目的 EFI Linux 启动标记。现有[内核配置](../../el1kvm/tests/uefi/linux.config)为 `CONFIG_NR_CPUS=2`，该启动项配合两个 vCPU 使用。测试复制 NVRAM 模板，磁盘只读，启动前后核对 SHA-256。本次磁盘摘要为 `38d79ff02c347b5bb13400c37c935338d1ceffb39f916bbf9600fd15bd680f96`。

## 验证了什么

- 双核及同核对照使用 `-accel kvm,kernel-irqchip=off -cpu host`。QMP 检查 KVM 已启用，逐条绑定 vCPU 线程，读回 Guest RAM 和每核的内核统计。两颗物理核上的长执行窗口存在重叠，固定到同一颗物理核时重叠计数为零。短窗口可能漏计，计数会随调度变化。
- 串口原文保留了从 EDK2 到 Linux 关机的输出。开头的 TRNG、驱动加载和 TPM 消息与原单核记录前十行一致。Linux 启动两颗 CPU，挂载根文件系统，运行 PID 1 和 BusyBox 后主动关机。两核的 `emulation_failures` 均为零。
- 四核和八核使用同一个[Guest 程序](../../el1kvm/tests/smp.S)。每核执行 262,144 次共享原子递增，分别记录 MPIDR、启动参数和 TLS。CPU0 与 CPU1 还验证了跨核页表失效、代码重写、定向 SGI、WFI、关核和再次启动。这两组没有启动发行版，也没有测量八颗核在同一时刻的并发度。
- [并发内存检查](../../el1kvm/tests/smp_memory.c)直接打开 `/dev/kvm`。两个 `KVM_RUN` 线程共享代码页并分别写数据页。主线程在同一用户地址替换代码页 15 次，检查两个核观察到的版本，读取并清空脏页位图 32 次。每次只有两个数据页置位。
- 单核回归覆盖直接 ioctl、11 个 QEMU 用例和在线迁移。离线检查节选覆盖 ASan、UBSan、4/16/64 KiB 模拟页、ABI 和两套后端的 DDK 构建。离线模拟页大小不改变原生后端对宿主页大小的要求。

## 仍然存在的限制

多核的 C 异常处理和映射修改仍共享 VM 锁。共享映射失效要等待在途执行窗口退出。对已进入 Guest 的核，新到达的 IRQ 在下次退出后重新检查，执行时间片由 2 毫秒的宿主定时器约束。当前保留用户态 GICv2。这里只验证了可信 Guest 的一组执行路径，未验证硬件 EL2 级别的安全隔离和多核性能扩展比。
