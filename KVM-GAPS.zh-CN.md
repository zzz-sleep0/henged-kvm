# Sparse-Henge · 和 ARM64 KVM 还差在哪里？

> 本文记录测试当时的版本和配置。当前进展见[项目首页](README.md)。原始日志、磁盘和本地构建目录未随源码分发。

**四颗 vCPU 可以同时创建。要是其中一颗正在忙，另一颗给它发了一次中断，它多久能收到？**

这比继续增加 vCPU 数量更值得先回答。当前版本已经让两颗物理核并行执行 Guest。核与核之间的通知、异常处理、地址空间切换和设备完成中断，仍然决定着整机能从多核获得多少收益。

2026 年 12 月 26 日，在 Android ARM64 手机核对。内核 `6.1.157-android14-11-o-g7cdd565ce1ed`，原版 QEMU 11.1.4，最初核对时 `el1kvm.ko` 的 Build ID 为 `8786805122a66dd5841372005d4172949adc6cc2`。原生 KVM 一侧采用本地使用的 Android 14 / Linux 6.1 DDK 普通 ARM64 KVM 源码和构建配置。源码中有条件的功能仍取决于硬件、内核配置和 VM 类型。没有在这台手机上切换到 EL2 KVM 进行跑分。

> 同日记录。该轮默认版 `1822f1ba112954e55be3849ab9afc2579198b1bd` 已修正 MMFR0 和未识别系统寄存器异常，加入运行中 vCPU 的主动通知、按截止时间退出、按页恢复写保护和内存统计。[实机记录](docs/2026-12-26-irq/README.zh-CN.md)保留每个阶段的版本和对照数据。

## 一、先把原版 QEMU 的默认参数还给它

这次的 13 组配置都指定 `-cpu host`，只用 KVM，关闭默认外设，保持 `-S` 暂停。通过 QMP 检查加速器、CPU 数量、设备和内存布局。9 组到达 `prelaunch`，各核 `el1_entries` 均为零。其余 4 组在 QMP 就绪前退出。实验没有加载固件或磁盘。

| 配置 | 手机上的结果 | 能判断什么 |
|---|---|---|
| `-machine virt -accel kvm`，2 核 256 MiB 和 4 核 4 GiB | 都能初始化，`arm_gic` 的版本为 2 | 本机 QEMU 能自动选用用户态 GICv2 |
| `kernel-irqchip=on`，2 核 | 仍为 `arm_gic`，版本 2 | 接受参数本身不能证明使用了内核中断控制器 |
| `gic-version=3`，默认加速器选项或显式关闭内核中断控制器 | 两组均被拒绝 | 这版 QEMU 的 KVM 路径不提供用户态 GICv3 |
| GICv2，4 核，`highmem=off,acpi=off` | 3 GiB 通过，4 GiB 超出 1 GiB | RAM 从 `0x40000000` 开始，32 位地址范围只剩 3 GiB |
| 只把 `highmem` 改为 `on` | 4 GiB 通过，RAM 末地址 `0x13fffffff` | 模块报告的 40 位 IPA 足以注册这段内存。再打开 ACPI 也能完成初始化 |
| 8 核与 9 核，256 MiB | 8 核能创建，9 核越过 KVM 上限 | 本版模块每 VM 最多 8 核 |

这 13 组只测初始化。随后用默认版执行了两项高地址验证。四核专项在 4 GiB RAM 的最后一页完成原子递增，并对两个高地址物理页做了跨核重映射。双核 EDK2 和 Linux实际使用了 4 GiB 配置，QMP 在 `0x13fed0000` 核对了 SMBIOS 表头。两项都使用 GICv2、`highmem=on,acpi=off`。完整 Ubuntu 的 PCI、磁盘、网络、重启、关机及 ACPI 路径仍待验收。

## 二、四核为什么可能还在排队？

### 一次跨核通知

[CPU 电平注入](el1kvm/uapi.c)已从 [VM 互斥锁](el1kvm/main.c)中拆出。睡眠中的目标使用原子唤醒序号与等待队列。正在运行的目标通过 [退出请求](el1kvm/shadow.c)和 `kick_process()` 得到通知。[入口循环](el1kvm/el1.c)核对中断快照和在途请求，仍保留 2 毫秒的物理时间片。

原生 KVM 的 CPU 中断路径（`arch/arm64/kvm/arm.c`）在电平变化时设置请求并调用 `kvm_vcpu_kick()`（`virt/kvm/kvm_main.c`）。它能唤醒睡眠者，也能通知正在另一颗物理核上运行的 vCPU 尽快回来处理请求。当前模块仍使用用户态 GICv2。

[现有定时器](el1kvm/timer.c)已区分虚拟和物理比较值。WFI 根据最近的有效期限等待，每轮最长 10 毫秒。运行中的 vCPU 按有效比较值和时间片终点中较早的时间设置绑核定时器，退出时复查电平，[报告给 QEMU](el1kvm/run.c)后再经过用户态 GIC。另一个区别是 WFE 和 SEV 当前按 HINT 完成。原生 KVM 在截获 WFE 时（`arch/arm64/kvm/handle_exit.c`）可以向调度器提示有 vCPU 正在自旋。

### 一次缺页

原生 KVM 的 `KVM_RUN` 在每颗 vCPU 上分别加锁，共享映射仍有自己的同步机制。这里的 [VM 互斥锁](el1kvm/main.c)在多核原生汇编窗口里释放。返回 C 后重新获取，缺页、部分系统寄存器、MMIO 和映射维护仍然串行。广播失效与撤销共享页别名还可能等所有在途窗口退出。[每核 8 组视图](el1kvm/el1.h)减少了切换后的重建，空区间 TLBI 和重复 IC 的两条捷径目前只在单核启用。

[三轮手机对照](docs/2026-12-26-irq/README.zh-CN.md)中，双 vCPU 配置下，目标核从忙循环进入 IRQ 向量并写回 MMIO 的 P50 从 1,803.96 降至 8.59 微秒。目标处于 WFI 时，P50 从 13.54 升至 25.83 微秒。发送者是另一颗物理核上的用户线程。需要继续拆分唤醒、调度、重新加锁和交付时间，并单测有并发负载时的设备中断。

诊断版双核启动中，两颗核退出窗口后重新取得 VM 锁累计各用 246.50、298.59 毫秒，209 次同步退出累计 4.08 毫秒。前两项含正常加锁和调度时间，不等于纯竞争时间。下一步应按异常类型区分锁内工作量和竞争时间，优先评估只涉及本核状态的操作。

## 三、为什么把内存和异常放在完整 VGIC 之前？

旧版单核 Debian 13 的累计记录来自另一份模块，包含登录后的观察时间。它能帮我们选择测量点。

| 边界 | 次数 |
|---|---:|
| 用户态进入 `KVM_RUN` | 335,503 |
| 完整进入 EL1 执行窗口 | 50,005,441 |
| 完整系统指令等陷入 `el1_sys_traps` | 21,130,603 |
| 取指和数据访问异常合计 | 19,485,571 |
| 用户态 MMIO 退出 | 176,626 |
| 向量内完成的间接分支 | 371,399,256 |

平均一次 `KVM_RUN` 里进入了约 149 次 EL1 执行窗口。还有一个细节，取指异常有 8,244,119 次，已有代码副本命中 8,219,288 次，新建执行页只有 10,424 次。**已经翻译好的代码，仍然可能为了重新建立映射而反复回来。** 命中时 [`sh_install_code()`](el1kvm/shadow.c) 还会校验原始内容。应分开计时视图淘汰、页表遍历、重新绑定和代码校验。次数不能换算成耗时比例，不能据此断定某一项最慢。

原生 KVM 借助 EL2 和 Stage-2 保留 Guest 自己的一级翻译。对照实现（`arch/arm64/kvm/mmu.c`）能按范围撤销、写保护，并在满足条件时使用大块映射。Sparse-Henge 由软件遍历 Guest 页表，再建立 4 KiB 影子映射。[进出窗口](el1kvm/entry.S)还涉及根页表切换和本地 TLB 失效。普通分支返回和间接跳转也有本项目特有的向量检查开销。

- **常驻内存**随工作集增长。触及的 RAM 页按需长期固定。保留执行副本的物理页另有一页原始快照和一页执行副本，同一物理页的这些内容跨核共享。当前缺少按冷页回收的常规路径。默认版已有固定页、幽灵内存和影子页表的即时统计。还需观察长时间运行的峰值和宿主内存压力。
- **失效范围**影响内存管理成本。内存槽修改仍释放整机缓存。[脏页清除](el1kvm/dirty.c)现按实际清掉的位撤销共享物理页上的可写别名，手动模式 GET 不改映射。已有 MMU notifier 和并发重映射测试，`KVM_CAP_SYNC_MMU` 仍为 0。扩大支持前应核对 API 对后备映射变化的要求（`Documentation/virt/kvm/api.rst`）。
- **容量与移植**受固定配置约束。当前上限为 8 个内存槽和 32 个 MMIO ioeventfd。DDK 的 KVM 内存槽总数（`include/linux/kvm_host.h`）为 `SHRT_MAX`。槽数影响内存分段、设备窗口及热插拔，与单段 RAM 大小是两回事。当前 EL1 后端要求宿主 4 KiB 页、39 位 VA 和 PAN。Guest 可使用 48 位 VA，低地址空间中另有过渡页保留区。

## 四、虚拟 CPU 说自己会什么？

最初的能力与寄存器快照和当前实机结果中，`-cpu host` 都使用模块的固定模型。`MIDR_EL1=0x410fd083`，`ID_AA64ISAR0_EL1=0`，`CNTFRQ_EL0=24 MHz`，寄存器列表仍包含 165 项。

1. **页大小声明已修正。** 按照 DDK 的 ARM64 寄存器定义（`arch/arm64/tools/sysreg`），原 `ID_AA64MMFR0_EL1=0x2` 错报支持 64 KiB。[当前值](el1kvm/uapi.c)为 `0x0f000002`，与[只支持 4 KiB 的页表遍历](el1kvm/memory.c)一致。旧快照若回写固定值 2 将被拒绝，同版单核在线迁移已经通过。
2. **未识别的系统寄存器访问已交给 Guest。** 参照原生系统寄存器处理（`arch/arm64/kvm/sys_regs.c`），[解码器](el1kvm/traps.c)将缺失描述的 MRS/MSR 转入 [Guest UNDEF](el1kvm/exceptions.c)。实机回归核对了两次异常返回及后续 MMIO。已识别但尚未支持的操作和其他后端错误仍需逐类检查，不能一律转成未定义异常。

虚拟 CPU 也没有声明 LSE 原子、CRC32 等能力。Guest 的运行库可能选用保守路径。要启用一项特性，需核对允许调度到的全部物理核心、上下文状态和迁移条件。虚拟 PMUv3、硬件断点和观察点、SVE、PAuth、MTE、AArch32 等能力有各自的宿主前提。可按实际 Guest 的指令使用情况逐项评估。宿主 perf 测到 vCPU 线程周期和 Guest 能使用虚拟 PMU 是两项独立能力。

## 五、还有哪些 KVM 基础设施？

| 方向 | 当前已有 | 最有价值的后续工作 |
|---|---|---|
| 中断控制器 | 用户态 GICv2、定向 SGI、CPU IRQ/FIQ、两类定时器 | 内核 VGIC 的设备创建、寄存器、路由、优先级、应答与完成、状态保存。若要支持 GICv3 机器，还要有重分发器和 CPU 系统寄存器接口 |
| VirtIO 与 PCI | MMIO、NISV、`KVM_IOEVENTFD` 可在内核通知设备后端 | 反方向完成通知还缺 `KVM_IRQFD`、resample、GSI 路由和 MSI 注入。ITS 随 GICv3 的 MSI 需求推进。用户态设备路径仍可使用 |
| 电源与时间 | PSCI 0.1/0.2、CPU 开关、待机、复位、整机关机 | 原生 6.1 可提供 PSCI 1.1、SMCCC 服务、TRNG、系统挂起、PTP 和有条件的 steal time。固件 TRNG 报错值得核对，TPM 依赖单独的虚拟设备 |
| 迁移与停机 | 脏页读清、手动保护、MP 状态、寄存器、事件和统计 FD，单核在线迁移通过 | 多核暂停、迁移和恢复时核对共享时钟、每核定时器、电源状态、待处理中断和设备完成，记录停机时间与恢复后进度 |
| 调试与进程接入 | 支持 `immediate_exit`、统计 FD，创建 VM 与 vCPU ioctl 需要 `CAP_SYS_ADMIN` | 常规非特权 VMM 不能仅靠节点权限接入。还缺 Guest 调试、通用 vCPU 属性、`KVM_SET_SIGNAL_MASK` 等，按实际 VMM 需求补齐 |

原生 VGIC（`arch/arm64/kvm/vgic/`） · 中断路由（`arch/arm64/kvm/vgic/vgic-irqfd.c`） · 定时器（`arch/arm64/kvm/arch_timer.c`） · PSCI 版本选择（`include/kvm/arm_psci.h`） · SMCCC（`arch/arm64/kvm/hypercalls.c`） · DDK 配置（`include/config/auto.conf`）

`KVM_CAP_DEVICE_CTRL=1` 说明有设备控制接口。真机对 VGICv2、VGICv3、ITS 的创建测试全部返回 `ENODEV`。在同级 EL1 上实现内核 VGIC 可以减少用户态往返，能节省多少时间要单独实测。原生 KVM 的硬件虚拟中断接口和 Stage-2 硬件隔离依赖额外的体系结构支持。现阶段仅面向可信 Guest，不能把 UAPI 兼容或启动成功当作同等隔离的证明。

## 六、下一轮怎样验收？

1. 继续保留单核功能与迁移、双核 Linux、四核高地址与八核专项回归。新增功能要核对寄存器声明、Guest 行为和状态恢复。
2. 对 WFI 唤醒变慢和忙核偶发的毫秒级长尾分段测量。区分等待队列唤醒、宿主调度、重新取得 VM 锁与进入 Guest。按工作集跟踪幽灵内存、影子映射与固定页的峰值。
3. 用原版 EDK2、完整 Ubuntu ARM64 的 4 KiB 内核和 qcow2 验收。先取 4 核、4 GiB、GICv2、高地址开启，记录固件到登录的串口、所有 CPU 上线、超过 4 GiB 物理地址的 RAM 实际访问、磁盘及网络收发、重启和关机。再对同一负载测 1、2、4 核吞吐、宿主 CPU 时间和常驻内存。记录绑核、频率与温度。
4. 根据这些结果排定缩小 VM 锁、减少影子页重建与内核 VGIC 的顺序。若目标机器明确要求 GICv3，则把 VGICv3 提到该机器的启动验证前。另做长时间负载及多核在线迁移。缺少同机 EL2 基线前，只报告本机的绝对数据和各版本间差异。

### 复现本次观察

在 `el1kvm` 下执行。要求当前加载的模块和本地 `el1kvm.ko` 一致，并有权限访问该设备。两项检查都用新的临时 VM。检查不装卸模块，不访问用户磁盘。

```sh
set -e
record=../artifacts/2026-12-26-kvm-gaps
work=$(mktemp -d)
clang -Wall -Wextra -Werror "$record/caps.c" -o "$work/caps"
"$work/caps"
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=tests TMPDIR="$work" python3 "$record/prelaunch.py"
```

[架构与幽灵内存](ARCHITECTURE.zh-CN.md) · 能力探测源码 · QEMU 检查源码
