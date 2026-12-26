# Sparse-Henge 的执行路径与验证记录

> 这份记录保留了早期原型和 C 参考后端的实验过程。当前默认 EL1 后端、幽灵内存、原版 EDK2 与 qcow2 的手机实测见 [Sparse-Henge 架构与同级虚拟化原理](ARCHITECTURE.zh-CN.md)。

2026 年 12 月 25 日 · Android ARM64 · 本地快照

**QEMU 11.1.4 已经能通过 KVM UAPI 驱动本项目的 C 参考后端。** 实测覆盖 11 个裸机镜像，包括 Guest 页表、UART、定时器、用户态 GICv2、virtio-blk、脏页日志，以及从一个已暂停的 QEMU 进程保存状态并由另一个进程恢复。恢复测试的目标进程没有加载原镜像，收到新串口数据后才完成异常返回和关机。最终 64 字节 RAM 与连续运行的 TCG 对照相同。

**验证范围**　测试运行真实的 QEMU 进程。进程内适配器将 KVM ioctl 分发给与模块共用的 C 代码。没有加载内核模块，没有把 KVM ioctl 交给宿主 KVM，也没有将外部 Guest 字节送入宿主原生 EL1。以下结果只覆盖列出的指令、设备及状态组合。尚未验证实际内核调度、硬件虚拟化、通用操作系统启动或在线迁移。

## 如何复现

在本项目所在的 ARM64 环境中执行。需要 Python 3、Clang、LLVM 工具和本地 DDK。QEMU 测试还要求宿主的 qemu-system-aarch64 同时支持 ARM KVM 前端和 TCG，以及测试用的 QMP 命令。

	cd el1kvm
	make check
	python3 tests/check.py --qemu
	make check-qemu
	make check-kernel
	make check-all

| 入口 | 做什么 |
|---|---|
| `make check` | 比较原程序字节与 ABI，使用本机头和 DDK 导出头验证文件操作、执行和错误路径。DDK 变体分别模拟 4、16、64 KiB 宿主页。 |
| `--qemu` | 只启动暂停的 QEMU，检查 QMP 状态、寄存器枚举、设备协商与统计。适配器未链接运行引擎，拒绝 `KVM_RUN`。 |
| `make check-qemu` | 先验证暂停路径，再编译链接解释器的独立适配器，运行内置测试镜像和 TCG 对照。 |
| `make check-kernel` | 离线测试后，用 DDK 隔离编译当前模块，核对 vermagic、符号和 Kbuild ABI。 |
| `make check-all` | 离线测试启用 ASan 和 UBSan，并执行全部 QEMU 测试、当前和历史模块构建。消毒器只用于离线可执行文件。 |

[测试入口](el1kvm/tests/check.py) 支持 `KDIR` 和 `CLANG` 覆盖。默认内核目录为 `ddk/opt/ddk/kdir/android14-6.1`。构建在临时目录进行，关闭模块 BTF，不会替换源码目录中的已有产物。缺少原始源码或 DDK 导出头时，脚本会显示相应的 SKIP。本次矩阵没有跳过这些检查。

## 当前执行路径

1. [设备与文件操作](el1kvm/main.c) 使用独立名称 `el1kvm`，避免占用宿主 `/dev/kvm`。参考模块若注册成功，预计节点为 `/dev/el1kvm`，权限 0600。VM 保存创建者地址空间。vCPU 和统计 fd 持有父文件引用，运行页要求共享、不可执行。运行锁保护单 VM 的槽和 vCPU 状态，睡眠时释放锁。
2. [UAPI](el1kvm/uapi.c) 提供 API 12、单 vCPU、8 个内存槽和 32 至 40 位 IPA。先调用 `KVM_ARM_PREFERRED_TARGET` 和 `KVM_ARM_VCPU_INIT`。寄存器探测分两次返回所需容量和列表，165 个 ID 无重复，其中 75 个核心条目和 62 个固定或受限条目。读写、复位及跨 VM 隔离均有测试。能保存 SIMD 寄存器值不意味着能执行 SIMD 指令。
3. [有界解释器](el1kvm/run.c) 从 vCPU 的 PC 取指，每次 `KVM_RUN` 最多 1024 步。设备读写退出时将方向、寄存器、长度、VA 和下一条 PC 保存在私有状态，再进入时只接收读回数据。先完成上次 MMIO，再处理 `immediate_exit`。未知指令报告带原始指令字的 `KVM_EXIT_INTERNAL_ERROR`。预算用尽返回 `-EAGAIN`，PC 可以继续执行。
4. [地址翻译](el1kvm/memory.c) 在 SCTLR.M 关闭时使用平坦地址。打开时接受小端、4 KiB 粒度、39 位 TTBR0_EL1 低地址区，最多从已注册 RAM 读取三级描述符。支持 1 GiB、2 MiB 块和 4 KiB 页，检查 AF、AP、PXN、UXN、上级表限制和 WXN。指令、自然对齐整数和 16 字节对齐的栈读写共用翻译逻辑。MAIR 可读写，不模拟缓存、内存排序或设备属性的全部效果。没有 TLB，修改页表后下次访问立即重读。不支持 TTBR1、地址标签、大端、硬件 AF 或脏位更新。
5. [异常与中断](el1kvm/exceptions.c) 在软件状态中更新 ESR、FAR、ELR 和 SPSR，按 EL0t、EL1t、EL1h 选择向量。SVC 保存下一条 PC，取指或数据中止保存故障 PC。异常向量第一次取指也发生翻译错误时保留初始故障并返回 `-ENOEXEC`，修复后可重试。宿主 RAM 拷贝失败返回 `-EFAULT`。设备退出携带 IPA，外部中止 FAR 保留原 VA。
6. [虚拟和物理定时器](el1kvm/timer.c) 使用 24 MHz 单调参考时钟。支持 CTL、CNT、CVAL、TVAL 和 EL0 访问控制。定时器电平变化通过 `KVM_CAP_ARM_USER_IRQ` v1 和运行页通知 QEMU，由用户态 GIC 通过 `KVM_IRQ_LINE` 回送 CPU IRQ 或 FIQ。WFI 和停机重试时每次最多等待 10 ms。支持 PSCI 0.1 和部分 0.2 调用、MP 状态、关机和重启请求。没有多核启动或完整掉电恢复。
7. [IOEVENTFD](el1kvm/events.c) 最多登记 32 项，支持长度和数据匹配。[脏页日志](el1kvm/dirty.c) 以宿主槽页为单位，支持自动清除、手动保护、初始全置位和掩码清除。Guest 页表粒度独立于宿主页大小。只有经参考后端写入 RAM 的字节触发记录，包括已写入一部分后失败的拷贝。QEMU 在用户空间直接修改的内存由它自行跟踪。
8. [二进制统计](el1kvm/stats.c) 通过 `KVM_GET_STATS_FD` 提供 3 项 VM 和 13 项 vCPU 累计计数，支持分段读取、定位和父 fd 关闭后的读取。指令数在 MMIO 完成后才增加。故障指令不计入完成数。QMP 同时读取 schema 和数值，交叉检查退出轨迹。

## QEMU 实测

[测试适配器](el1kvm/tests/qemu.c) 仅供指定的测试进程使用。控制文件为临时普通文件，VM 和 vCPU 通过 memfd 与运行页连接。ARM CPU 探测会独立打开默认路径，测试也把该路径指向控制文件。适配器拒绝未知的 KVM fd。QEMU 负责镜像装载、内存分配、设备模拟、QMP 和迁移。适配器与模块共用 UAPI、指令和设备逻辑，文件服务、时钟与等待由用户空间替代。离线 [文件操作测试](el1kvm/tests/check.c) 则直接调用模块文件操作，使用模拟的内核服务。

[QMP 测试](el1kvm/tests/check_qemu.py) 在 `virt,highmem=off,gic-version=2` 上分配 64 MiB RAM、一个 AArch64 vCPU，指定用户态 irqchip。入口 IPA 为 `0x40200000`，结果页为 `0x40300000`。先确认暂停和加速器状态，再运行[镜像](el1kvm/tests/virt.S)。通过 QMP `pmemsave` 独立读取物理内存，并检查串口、退出序列、计数和 `guest-shutdown`。TCG 对照使用 Cortex-A53，移除测试适配器。

| 镜像 | 参考路径的可观测结果 | TCG 对照 |
|---|---|---|
| `virt` | 读取 PL011 ID，PSCI 0.2，串口输出 SH2 和换行 | PSCI 1.1，输出 SH1 和换行 |
| `irq` | 两次 WFI 和 ERET，定时器电平 1 → 0 → 2 → 0，GIC PPI 27 和 30，串口输出 KN 和换行 | 相同 |
| `calls` | 原型 12 字指令和改码，X0 为 84、1047、1089、1132，TPIDR_EL0 为 5、47、89、132 | 相同 |
| `abort` | 原始 el1mmio 写读 PL011 分频寄存器得到 0x5678。平坦地址空洞的普通 LDR 得到 0，ESR 为 0 | 同一空洞进入外部中止处理，返回 0x33，ESR 为 0x96000010 |
| `nisv` | 成对读无有效单寄存器 syndrome，QEMU 注入外部中止，ESR 为 0x96000010，SP 未写回 | 相同 |
| `mmu` | 2 MiB 引导块、4 KiB 虚拟别名、原始 12 字主程序及 16 字处理程序，L3 空洞产生 0x96000007，处理值 0x33，返回 0x55 | 相同 |
| `svc` | 原始 el1guest 主程序及处理程序运行两次，SVC #0 写回 42，两次返回 0x55 | 相同 |
| `el0` | EL0 读、写和取指权限异常依次为 0x9200000f、0x9200004f、0x8200000f，再执行 SVC #0x1234 | 相同 |
| `alu` | 32 和 64 位边界、NZCV、CBZ/CBNZ 和向后条件分支，最终求和 13 | 相同 |
| `block` | [virtio-blk](el1kvm/tests/block.inc) 从临时只读盘取第 3 号扇区，结果 512 字节、完成长度 513、中断号 48。分别启用和关闭 IOEVENTFD | 相同 |
| `checkpoint` | 源进程在 EL1h 同步向量等待，目标进程从 0x60000a4c 恢复，接收新 UART 输入并 ERET | 与不中断执行的最后 64 字节一致 |

### 三种空洞为什么不同

- 普通 `KVM_EXIT_MMIO` 暴露一次可由用户态响应的总线访问。此处 QEMU 11.1.4 对地址 0x50000000 的普通读没有请求外部中止。离线测试另行验证了 VMM 可以在继续前显式注入中止。回归保留上述差异。
- 选择启用 `KVM_CAP_ARM_NISV_TO_USER` 后，未映射的成对读写返回 `KVM_EXIT_ARM_NISV`。QEMU 通过 `KVM_SET_VCPU_EVENTS` 请求外部中止。没有该注入时，允许修复槽后在原 PC 重试。
- Guest 三级页表将 VA 0x6001e024 映射到 PL011 的 IPA 0x09000024，邻页 VA 0x6001f000 无效。只有前者产生一写一读两次 MMIO 退出。后者直接进入 Guest 同步异常向量，ELR 为 0x60000120，FAR 为 0x6001f000。这里使用标准设备页地址，没有沿用早期实验将描述符第 20 位作为 MMIO 标记的约定。

### 用户态设备与状态恢复

- 对 `mmu` 发起 QMP `calc-dirty-rate` 位图测量。QEMU 以参数 3 启用手动保护和初始置位，读取并清除 16,384 个 RAM 页的标记。执行后 `KVM_GET_DIRTY_LOG` 仅报告第 768 页，即结果页。按 4 KiB 页验证位图，整数 MiB/s 的速率读数可能为零。
- 对 `block` 分别使用 IOThread 加 IOEVENTFD 和普通 MMIO，QEMU 块统计均报告读一次、512 字节、零写入。队列号 0 的通知地址为 0x0a000050。前者注册和撤销一次数据匹配事件，40 次用户态 MMIO 加一次直接通知。后者 41 次用户态 MMIO。两者都核对了设备协商、完整扇区、队列和中断确认。
- 对 `checkpoint`，源进程在 L3 数据中止向量中输出 W，进入 WFI 后由 QMP 暂停，保存本地迁移文件并退出。目标进程独立启动，没有镜像装载器。恢复后先核对暂停状态和 RAM，再通过新的本地串口连接发送 M。PL011 RX 中断唤醒 Guest，回显 M 并返回。最终 8 个字依次为 `0x4242、0x33、0x8484、0x33、0x96000007、0x600000a0、0x6001f000、0x4d`。等待标记本身不通过 UAPI 迁移，Guest 会重新检查设备状态并在需要时再次 WFI。

### 兼容性和证据边界

- 本机头、DDK 导出头和 Kbuild 的 [248 项常量及布局](el1kvm/tests/abi.c) 逐字节一致。运行页结构为 2352 字节，寄存器结构为 864 字节。ABI 表 SHA-256 为 `d9eb66db3cc46fe2b34e4dfd01e31ece34ff53d9926e7f2ea2dec0a63ed9ba65`。这些是已使用字段的对照结果，不能换算成 KVM 兼容率。
- 离线测试额外覆盖 [131 页脏位图](el1kvm/tests/dirty.h)、[权限与向量修复](el1kvm/tests/stage1.h)、[784 组算术和 256 种 NZCV 条件](el1kvm/tests/alu.h)，并逐字核对原始程序。等待测试使用可控时钟和钩子，不能证明实际内核调度竞争下的行为。
- Android 6.1 的 定时器枚举（`arch/arm64/kvm/guest.c`） 仅含虚拟定时器三个 ID。参考后端还提供物理定时器三个 ID，并允许设置物理计数偏移。虚拟计数和比较寄存器按 历史 UAPI 编码（`arch/arm64/include/uapi/asm/kvm.h`） 交换，Guest 按架构编码访问。
- 无内核 VGIC、PMU、SVE、AArch32 或完整 ARM64 指令集。没有将早期原生 EL1 入口接到外部内存。保留的 [历史实现](el1kvm/legacy/main.c) 只参与独立构建，仍然使用原有的 kvm 名称。目录里的旧 `el1kvm.ko` 属于历史实验，不能用来验证当前参考代码。
- 对照依据为本地 DDK 的 KVM API（`Documentation/virt/kvm/api.rst`）、ARM64 UAPI（`arch/arm64/include/uapi/asm/kvm.h`）、描述符定义（`arch/arm64/include/asm/pgtable-hwdef.h`）、脏位图（`virt/kvm/kvm_main.c`） 和 ARM64 MMIO（`arch/arm64/kvm/mmio.c`）。

---

## 历史实验和重构前的证据

以下第 1 节记录原用户态原型，第 2 至 5 节分析独立内核实验和重构前的 el1kvm。内核实验的数字来自源码断言、已有目标文件和静态推算，没有实测其原生 EL1 执行时间。

## 1. 一次缓存命中省掉了什么

用户态测试把模拟寄存器的初值设为 5。每次调用先把立即数加到模拟寄存器，再把相邻数据页中的 1000 加到**返回值**。第三次调用前，测试程序把立即数从 42 改为 43。

| 测试步骤 | 模拟寄存器变化 | 返回值 | 累计异常 | 累计翻译 |
|---|---|---:|---:|---:|
| 普通页对照 | 5 → 5 | 84 | 0 | 0 |
| 第一次调用 | 5 → 47 | 1047 | 1 | 1 |
| 再次调用 | 47 → 89 | 1089 | 2 | 1 |
| 改码后调用 | 89 → 132 | 1132 | 3 | 2 |

21 次运行全部通过，20 次复测的标准输出逐字一致。重建的可执行文件与现有 `sparse-henge/proto` 逐字节相同。环境是 AArch64、4 KiB 页、Clang 21.1.8，使用 [Makefile](experiments/sparse-henge/Makefile#L1) 默认编译选项。

第二次调用是关键。程序每次都从原页进入，信号处理函数用原页地址和页内容的版本值判断是否复用译页。所以命中缓存省掉了**再次翻译**，仍有一次进入处理函数和整页检查的成本。这里测试的是一页手写程序、一个虚拟寄存器和一次跨页数据访问，没有覆盖通用 ARM64 指令或多 vCPU。

可对照 [翻译与缓存判断](experiments/sparse-henge/proto.c#L80)、[调用入口](experiments/sparse-henge/tramp.S#L17) 和 [测试及断言](experiments/sparse-henge/proto.c#L163)。

## 2. 内核实验分别想证明什么

下表按实验问题分组。目录是独立模块，源码中的 PASS 条件只对所在模块有效。

| 实验与源码 | 设计意图和通过条件 |
|---|---|
| [el1lab](experiments/el1lab/main.c#L182) → [el1remap](experiments/el1remap/main.c#L223) | 两次调用都只要求翻译一次。前者要求两次同步异常，后者要求一次。这里开始尝试连后续进入页时的异常也一起省掉。 |
| [el1table](experiments/el1table/main.c#L455) → [el1pages](experiments/el1pages/main.c#L492) | 前者分别检查 1 次取指异常、1 次翻译、10 次 SVC 异常。后者增加多页、未定义指令及代码变化后的重译检查。 |
| [el1mmu](experiments/el1mmu/main.c#L481) → [el1shadow](experiments/el1shadow/main.c#L575) | 分别检查虚拟寄存器的变化、部分宿主寄存器保持原值，以及两次结果相同、首次取指异常和映射替换各一次。 |
| [el1cache](experiments/el1cache/main.c#L623)、[el1ghost](experiments/el1ghost/main.c#L593)、[el1ghost2](experiments/el1ghost2/main.c#L680)、[el1walk](experiments/el1walk/main.c#L722) | 共享一组预期值。前两次返回 0x2468，改码后返回 86，共两次翻译、两次失效，执行被拒至少一次。第四次返回值只打印。[4 KiB 页与 2 MiB 块的解析结果](experiments/el1walk/main.c#L672)也只打印。 |
| [el1exc](experiments/el1exc/main.c#L573)、[el1guest](experiments/el1guest/main.c#L726)、[el1fault](experiments/el1fault/main.c#L753) | 前两者检查 Guest 处理 SVC 后的返回或写回值，后者检查两次数据异常及处理结果 0x33。 |
| [el1mmio](experiments/el1mmio/main.c#L790) | 在模块内模拟设备，要求两次调用各返回 0x55，合计两读两写，读回 0x5678，异常结果为 0x33。PASS 和 FAIL 都会走到返回 0，加载结果不能代替测试日志。 |
| [el1bench](experiments/el1bench/main.c#L562) | 测量三组负载的首次、第二次和后续 100 次调用，没有 PASS 判断。 |
| [el1kvm](el1kvm/legacy/main.c#L1367) | 初始化时准备内置程序并注册设备。此处没有沿用上一个实验的结果断言。 |

### 如何读性能数字

[三段测试代码](experiments/el1bench/main.c#L489)各自循环 10,000 次。按循环边界计算，`native` 每轮 3 条 Guest 指令，`sens` 和 `marker` 每轮各 5 条。每组调用 1 + 1 + 100 次。三组都登记到相同的页面处理流程中，不能把 `native` 首次调用的时间当作纯算术成本。

- 首次与第二次的差值包含首次页面处理、缓存预热及测量波动。后续 100 次的均值适合比较这三段程序的重复执行开销。
- [每页 traps](experiments/el1bench/main.c#L400) 只统计取指类事件。[总计数](experiments/el1bench/main.c#L587) 汇总三组，异常类别按低三位分桶。
- 按 [指令分类](experiments/el1bench/main.c#L140) 和 [模拟分支](experiments/el1bench/main.c#L340)，`marker` 每轮有两次需要单独模拟的操作。若每轮完整执行，每次调用预计有 20,000 次此类操作。`svc_count` 只统计原始指令就是 SVC 的情形，因此不能用它验证这个数。

## 3. 追踪历史实现的一次 KVM_RUN

对比 [el1mmio 的程序](experiments/el1mmio/main.c#L679) 和 [el1kvm 的程序](el1kvm/legacy/main.c#L1281)，主程序的 12 个指令字与异常处理程序的 16 个指令字逐项相同。两个实验的区别集中在何时启动、执行状态来自哪里、谁来响应设备读写。

    模块初始化 → setup_guest → 内置主程序、异常处理程序、测试内存
    应用配置   → VM 和 vCPU  → 内存范围、寄存器记录、共享运行页
    KVM_RUN    → kvm_guest_setup_and_run → sh_call_asm3 → 固定入口 gva

### 状态由谁持有

| 状态 | 在哪里保存 | 执行时如何使用 |
|---|---|---|
| 程序与内存 | [setup_guest](el1kvm/legacy/main.c#L1290) 一次性分配 4 MiB，填入内置代码和测试页表 | [shadow_init](el1kvm/legacy/main.c#L420) 初始化 512 个 4 KiB 页，即 2 MiB。另有 [8 个页面跟踪项](el1kvm/legacy/main.c#L108)，[初始登记 4 页](el1kvm/legacy/main.c#L1359)。三种数字描述不同对象。 |
| VM 的内存配置 | [内存注册](el1kvm/legacy/main.c#L1140) 只保留物理起点和长度 | 未使用应用的内存地址和槽号。`guest_from_userspace` 只见声明和读取，[shadow_apply_slot](el1kvm/legacy/main.c#L516) 只见定义。 |
| vCPU 的通用寄存器和程序计数器 PC | [单寄存器接口](el1kvm/legacy/main.c#L905) 保存到 vCPU 结构体 | [运行函数](el1kvm/legacy/main.c#L1237) 每次传递固定入口和模块数据，没有从该结构恢复 PC 和整套通用寄存器。能读回写入的值，仍不足以证明该值影响了执行。 |
| 模拟系统寄存器 | [部分读写](el1kvm/legacy/main.c#L954) 直接访问模块全局的 `led` | [进入前](el1kvm/legacy/main.c#L1243) 重设若干字段，包括虚拟 TPIDR、DAIF 和 VBAR。不能推定不同 VM 各自拥有独立的完整 CPU 状态。 |
| 运行与退出信息 | [每个 vCPU 的共享运行页](el1kvm/legacy/main.c#L811) | 可传递退出原因。函数正常返回且退出原因为零时，[统一填入关机事件](el1kvm/legacy/main.c#L1259)。该值本身不能证明 Guest 请求了关机（`Documentation/virt/kvm/api.rst`）。 |

### 两个汇编入口的差异

[vec.S 的上下文入口](el1kvm/vec.S#L42) 描述了 `sh_enter_guest` 保存宿主上下文、装入 Guest 寄存器的流程。[异常处理和返回](el1kvm/vec.S#L104) 依赖该上下文。[实际调用点](el1kvm/legacy/main.c#L1254) 进入的是 [sh_call_asm3](el1kvm/vec.S#L217)，这是一个较短的函数调用入口，未建立上述完整上下文。

对 `main.o` 和 `el1kvm.ko` 的调用重定位核对也显示了对 `sh_call_asm3` 的调用，未见对 `sh_enter_guest` 的调用。后者虽出现在模块符号表中，单看符号表会高估接入程度。**历史入口与异常返回所需的上下文不一致，实际运行存在内核稳定性风险。** 本次没有在设备上试载，无法断言具体运行结果。

### 为什么早期 MMIO 自测不能代表用户态往返

1. [el1mmio](experiments/el1mmio/main.c#L579) 用模块内的寄存器数组直接完成读写。同一个 Guest 可以连续执行，无需应用处理设备事件。
2. [el1kvm 的 MMIO 分支](el1kvm/legacy/main.c#L724) 要求活动 vCPU 关联了父 VM。[创建 vCPU](el1kvm/legacy/main.c#L1119) 时对象清零，分配运行页并返回文件描述符，全文件未见父 VM 关联赋值。沿该创建流程，分支条件不成立。
3. 本地 KVM 文档（`Documentation/virt/kvm/api.rst`） 将一次设备访问分成退出、应用处理、再次运行并完成待处理操作几个环节。历史运行函数从固定入口开始，未看到从上次退出位置继续执行的完整路径。

## 4. 历史实现中应用能查询到什么

按三个顶层命令分发函数计数，设备有 4 个命令，VM 有 4 个，vCPU 有 7 个，合计 15 个命令分支。能力查询内嵌的选项另计。这是分支数，不能当作兼容率。

| 可见接口 | 代码核对 | 对照依据 |
|---|---|---|
| [设备查询](el1kvm/legacy/main.c#L1180) | API 版本为 12，设备报告 12 项能力。声明支持立即退出，运行入口却没有读取 `immediate_exit`。 | 版本定义（`include/uapi/linux/kvm.h`）、运行页输入（`Documentation/virt/kvm/api.rst`） |
| [VM 命令](el1kvm/legacy/main.c#L1113) | 只接受编号 0 的 vCPU。未见设备层所声明的 IOEVENTFD 与设备创建操作。内存配置只保留两个数值。 | 内存槽（`Documentation/virt/kvm/api.rst`）、事件通知（`Documentation/virt/kvm/api.rst`）、创建设备（`Documentation/virt/kvm/api.rst`） |
| [寄存器列表](el1kvm/legacy/main.c#L1056) | 37 个核心条目加 56 个探测条目，共 93 项，去重后为 92 个 ID。[MIDR_EL1](el1kvm/legacy/main.c#L826) 和 [CSSELR_EL1](el1kvm/legacy/main.c#L868) 使用同一个 ID。 | 列表语义（`Documentation/virt/kvm/api.rst`） |
| [寄存器读写](el1kvm/legacy/main.c#L935) 与 [设备属性](el1kvm/legacy/main.c#L1095) | 浮点寄存器分支读零、写入不保留。设备属性的读写分支均直接返回成功。部分标识寄存器返回预设值。 | 单寄存器写入（`Documentation/virt/kvm/api.rst`）、读回（`Documentation/virt/kvm/api.rst`） |

## 5. 重构前的判断依据

| 待验证的问题 | 最小可观察结果 | 当时结论 |
|---|---|---|
| 译页缓存是否有效 | 同一代码再次进入时，异常数增加但翻译数不变。改码后结果和翻译数同时变化。 | 用户态已实测 |
| Guest 是否来自应用 | 两个不同的外部测试程序或不同入口，能产生各自预期的独立结果。 | 现有调用使用内置程序 |
| 寄存器设置是否参与执行 | 初值改变时，Guest 的运算结果随之改变，退出后读回的值也体现执行进度。 | 只确认了部分接口存取 |
| 设备访问能否继续 | 应用收到访问请求，提供返回数据，再进入后 Guest 使用该值并继续，同一次操作只完成一次。 | 当前创建路径无法到达该分支 |
| 结束原因能否信任 | 主动关机、普通返回、设备退出和内部错误分别留下可区分的结果。 | 存在默认关机事件 |

**判断进度最有价值的一条证据**是外部测试程序的结果确实受应用设置的内存、入口和一次设备读回值共同影响。仅凭能力查询成功、模块注册成功或关机事件都无法证明这一点。

## 6. 原始快照与当前构建标记

- 本机 `uname -r`、生成的 UTS_RELEASE（`include/generated/utsrelease.h`） 和 22 个现有模块的 `vermagic` 版本字段均为 `6.1.157-android14-11-o-g7cdd565ce1ed`。
- 同一 DDK 的 kernel.release 另记为 `6.1.166-dirty`。这个文件不能单独代表现有模块的编译目标。版本字符串相同也无法证明模块可以安全加载或正常运行。
- 供后续比较的 SHA-256 前 16 位分别为 `proto.c` 的 `8b49da652dcbf82b`、`el1kvm/legacy/main.c` 的 `84325641a5d61bae`、`el1kvm/vec.S` 的 `eb0b5eeac142449d` 和 `el1kvm/el1kvm.ko` 的 `5605de3cc956bf31`。原始文件与 备份校验清单 一致。临时目录中的参考模块和历史模块均已完成 DDK 构建。原内核使用 Clang 17.0.2，本地使用 Clang 21.1.8，Kbuild 报告了编译器不同的警告。
