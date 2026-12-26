# 手机实测记录 · 间接分支与 BusyBox

> 本文记录测试当时的版本和配置。当前进展见[项目首页](../../README.md)。原始日志、磁盘和本地构建目录未随源码分发。

2026 年 12 月 26 日。手机物理 CPU 7，未锁频，单 vCPU，原版 QEMU 11.1.4 与 AArch64 EDK2。Guest 都通过手机 `/dev/kvm` 执行。脚本制作新盘时使用 QEMU 的 `-machine none -S` 块设备任务转换格式，不启动 Guest，不计入启动时间。

## 哪几个版本在做比较？

| 版本 | 已加载的模块 Build ID | 用途 |
|---|---|---|
| A | `71c95329e5647c512f5f029091f543e06ffd5762` | 上轮计数器版 |
| 分类 | `5110f2b13f07cfe001c205ee7089d5c73785cb67` | 临时插桩，单独观察分支分布 |
| B | `1a3b27ce3e31d649be044e3ba7eb1da88cea26ff` | 只修改异常向量，用于和 A 对照 |
| C | `7de5e2ed4845f207f96f7f5a5c7db77cda5a70b1` | 最终模块，包含 B 和后续用户态兼容性修正 |

[架构文档](../../ARCHITECTURE.zh-CN.md)第 10.5 节比较 A 和 B，第 11.1 节用 C 启动两份盘。正式模块均使用默认 Android DDK 构建。DDK 提示编译器版本不同，内核记录为 Clang 17.0.2，本地为 21.1.8。汇编检查覆盖 4 KiB 对齐、16 个向量槽、无代码重定位，另有 5 处 GKI 调用检查。

分类记录的 `branch_high` 表示执行窗口里启用了高地址映射，不能据此判断跳转的实际目标。`branch_full` 统计的是计数器填满后的完整返回，包含其他计数器触及上限的情况。这两项都不参与性能计算。

## 固定工作量与整机启动

- 固定循环 A 和 固定循环 B 的基准 ELF 摘要一致。每轮只执行一次被测间接分支，直接分支对照为零。每个样本核对 `el1_indirect`、`el1_fast_indirect`、循环剩余次数和时间片重试数。统计读取、vCPU 初始化和寄存器设置均在计时区间外。线程周期还包含两次读取线程 CPU 时间的系统调用。无权读取硬件计数器时脚本仍输出线程时间，缺失或复用的周期数据不做外推。
- 整机启动 A 和 整机启动 B 各三轮，每行 JSON 对应一次启动。`el1_indirect` 包括向量和 C 路径，`el1_entries` 是完整进入执行窗口的次数。`run_calls` 是用户态进入 `KVM_RUN` 的次数。三个指标分别计数。
- 硬件计数器按 B 第一次 → A 连续两次 → B 第二次 的顺序补测。每个文件末尾的比较列只对应当次命令指定的基线。下表取自全部四行 JSON。计数器绑定 QEMU 的 vCPU 线程，包括它执行的用户态和内核态工作，不含其他 QEMU 线程。`vcpu_instructions` 统计这条线程执行的指令，不能用来代替 Guest 的指令数。

| 顺序 | 版本 | 启动至关机（秒） | vCPU 时间（秒） | vCPU 周期 | vCPU 指令数 |
|---|---|---:|---:|---:|---:|
| 1 | B | 5.824 | 1.293 | 1,803,240,271 | 1,506,637,939 |
| 2 | A | 5.801 | 0.925 | 1,864,769,127 | 1,533,513,572 |
| 3 | A | 5.743 | 1.158 | 1,778,003,396 | 1,524,471,024 |
| 4 | B | 5.758 | 0.891 | 1,810,212,267 | 1,510,357,895 |

两组比较分别使用相同的固件、磁盘和 CPU。原盘每次读取 4,625,920 字节，串口摘要一致。保留的优化消除了按寄存器编号逐项查找的长路径，每次间接跳转仍检查目标。X3 的个别测试变慢，X30 返回没有测出周期收益，无法据此断言整机加速。

## 换上现成的用户态程序

本次使用本机静态 AArch64 BusyBox 1.36.1.1，文件 SHA-256 为 `4d60ab3f5a59ebb2ca863f2f514e6924401b581e9b64f602665c008177626651`。单独生成的本地测试盘为 `../sparse-henge-busybox.qcow2`，SHA-256 为 `38d79ff02c347b5bb13400c37c935338d1ceffb39f916bbf9600fd15bd680f96`。原始 BusyBox 随盘保存。对外发布时可只提供源码和构建步骤，由使用者指定自己的可信二进制。

[脚本](../../el1kvm/tests/uefi/busybox.sh)运行在 Guest 内。三次早期失败分别发生在兼容 HINT、读取清零权限、读取 CPU 特性寄存器处。最后一处由 Guest 的 Linux 异常向量处理。配套测试用一个自定义 Guest 向量核对了原始 ELR、ESR、SPSR、目标寄存器和 ERET 后的返回值。新盘单次通过，只证明这组用例跑通。串口里的固件 TRNG 和 TPM 提示在原盘上也存在。

BusyBox 启动 · 串口 · C 启动原盘 · C 重建不带 BusyBox 的磁盘 · B 功能检查 · C 功能检查 · 离线回归

## 怎样复现？

以下命令在 `el1kvm` 目录执行。设备测试要求已加载相应版本。测试脚本比对 Build ID，不负责装卸模块。

```sh
make -s -C ../ddk/opt/ddk/kdir/android14-6.1 -j3 M="$PWD" ARCH=arm64 LLVM=1 CONFIG_DEBUG_INFO_BTF_MODULES= modules
make check
make check-device-functional DEVICE_ARGS='--cpu 7'
make check-device DEVICE_ARGS='--cpu 7 --branches'
python3 -u tests/check_device.py --module el1kvm.ko --cpu 7 --pmu   --linux-disk ../artifacts/sparse-henge-linux.qcow2
python3 -u tests/check_device.py --module el1kvm.ko --cpu 7 --pmu   --linux-disk ../artifacts/sparse-henge-busybox.qcow2
```

指定本地静态 ELF 重新生成一份盘。`--save-disk` 只写新文件，`--pmu` 为可选项。使用行为可控的可信 Guest。

```sh
python3 -u tests/check_device.py --module el1kvm.ko --cpu 7   --linux-out .efi-build --busybox "$BUSYBOX"   --save-disk ../artifacts/busybox-local.qcow2
```

复现历史对照时，在本次源码的独立副本中反向应用 compat.patch 可恢复 B 的模块源码和计时用的 `init.c`、`payload.S`，再反向应用 branch.patch 可恢复 A 的模块源码。从 A 正向应用 profile.patch 得到单独的分类采样版。补丁路径使用 `-p1`。已在独立目录比对恢复后的源码并重新编译计时程序，ELF 摘要与两组固定循环日志一致。补丁只覆盖相关源文件，目录、工具链或调试信息变化可能影响 Build ID。
