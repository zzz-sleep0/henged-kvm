# 手机实测记录 · 连续读取虚拟计数器

> 本文记录测试当时的版本和配置。当前进展见[项目首页](../../README.md)。原始日志、磁盘和本地构建目录未随源码分发。

对应[架构文档第 10.4 节](../../ARCHITECTURE.zh-CN.md#104-读时钟快了十倍启动也会跟着变快吗)。设备为 Android ARM64，物理 CPU 7，未锁频。虚拟 CPU 为单核，时钟为 24 MHz。宿主硬件计数器为 19.2 MHz。所有性能数据来自手机上的 /dev/kvm。

## 两种测量分别回答什么问题？

- fixed.log 记录相同数量的计数器读取要占用多少线程 CPU 时间。单位为纳秒。一次预热后取五次的中位数。每次包括 32,770 次 CNTVCT 和一次 CNTPCT，读 XZR 也计入。基准还执行两次 SCTLR 读取、比较和分支。
- after.log 和 before.log 记录同一份 EDK2 和 Linux qcow2 启动至正常关机的时间。最终版先跑三轮，再换回旧版跑三轮。每个 JSON 对象对应一次完整启动。vcpu_s 为 QEMU vCPU 线程的调度运行时间，runqueue_s 为可运行但等待调度的时间，wall_s 为启动到关机的实际经过时间。
- functional.log 记录最终版功能检查的输出摘要，省略各 QEMU 用例的重复统计字典。覆盖直接 ioctl、11 个 QEMU 用例和在线迁移。

启动记录中的 el1_sys_counter 是完整退出次数，el1_fast_counter 是向量内完成的次数。旧版缺少后者，按零处理。每轮先求和，再计算各轮中位数。两种处理均可能留在同一次 KVM_RUN 内。

## 实验顺序

| 阶段 | 原始记录 | 用途 |
|---|---|---|
| 单独分类 | profile.log | 统计同一 PC 连续取时、权限级别和定时器状态，额外插桩不参与性能比较 |
| 只读一次就采样 | 旧版 · 试验版 | 观察普通 MRS 和 TLS 完整退出增加的现象 |
| 连续两次才采样 | 旧版 A · 试验版 B | 按 A、B、B、A、A、B 运行。此版仍会挤占 MRS 快路径 |
| 允许普通 MRS 在向量里结束采样 | 最终版 · 旧版 | 最后两组相邻测试，用于第 10.4 节的启动表格 |

同一旧版在三组测试中的 vCPU 时间中位数分别为 0.787、0.987、1.092 秒。保留所有版本的记录，便于区分代码差异和设备运行状态的变化。最终版的三次 vCPU 时间都比相邻旧版的三次高。固定次数的轮询收益不能直接推算为整机收益。

## 怎样复现？

在 el1kvm 目录执行。测试依赖已经加载的相应模块，脚本会比对 Build ID。默认 DDK 构建和验证使用以下命令。

```sh
make -s -C ../ddk/opt/ddk/kdir/android14-6.1 -j3 M="$PWD" ARCH=arm64 LLVM=1 CONFIG_DEBUG_INFO_BTF_MODULES= modules
make check
make check-device-functional DEVICE_ARGS='--cpu 7'
python3 -u tests/check_device.py --module el1kvm.ko --cpu 7 --runs 3 \
  --linux-disk ../artifacts/sparse-henge-linux.qcow2 \
  --baseline ../artifacts/2026-12-26-counter/before.log
```

固定工作量程序使用 [init.c](../../el1kvm/tests/linux/init.c) 的 ioctl 辅助函数，Guest 指令出自 [payload.S](../../el1kvm/tests/linux/payload.S) 的 counter_driver。在新旧模块上运行同一个可执行文件。

```sh
work=$(mktemp -d)
clang --target=aarch64-linux-gnu -isystem ../ddk/opt/ddk/kdir/android14-6.1/usr/include \
  -nostdlib -static -ffreestanding -fno-stack-protector -fno-builtin -mgeneral-regs-only \
  -Oz -Wall -Wextra -Werror -fuse-ld=lld -Wl,-e,_start -DSH_NATIVE=1 -DSH_DEVICE=1 \
  -Itests/linux ../artifacts/2026-12-26-counter/fixed.c tests/linux/payload.S -o "$work/fixed"
sha256sum "$work/fixed"
taskset -c 7 "$work/fixed"
```

固定工作量程序编译后，功能测试增加了对第二次 MRS 命中的严格断言。该测试函数也会被链接进程序，但计时入口不会调用它。因此按当前源码编译时，整个 ELF 的摘要与日志所记不同。已逐字节比对，96 字节的 Guest 程序完全一致，SHA-256 为 `f0e5a218339b187e1078afdb92e9faba542592a685a2cbc3dc6edd09cf5e1bea`。
