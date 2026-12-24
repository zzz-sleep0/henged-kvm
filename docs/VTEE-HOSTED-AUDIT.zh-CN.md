# Hosted Linux v0.3.0 补丁审计与 vTEE 验证边界

基线为 [5b1ce8d](https://github.com/zzz-sleep0/henged-kvm/tree/5b1ce8d6321b36019e7382593b3193b6807720c0)。
共 42 份补丁，0026 和 0035 缺号。与本地 5cd1e96 对应文件逐个比较，
41 份补丁相同，0016 及 hosted-abi.h 不同，events.h 相同。后续树新增的
0045 至 0065 不在范围内。哈希见 [清单](../tests/vtee/hosted-0.3.sha256)。

这是逐文件职责审计。每行列出补丁修改文件中的一个代表和验证边界。
未把整套补丁应用到 Linux 源码或启动旧内核。没有一行代表已证明 EL1 强制隔离。
旧协作调用、构建开关和 Linux 调度细节都不构成通用指令翻译规则。

| 补丁 | 范围 | 行为 | 代表文件 | 验证边界 |
|---|---|---|---|---|
| [0001](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0001-hosted-entry.patch) | 启动 | 入口与初始映射 | `arch/arm64/include/asm/kernel-pgtable.h` | 待验证原版 Image 入口条件 |
| [0002](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0002-hosted-safe-pagetables.patch) | 内存 | 早期页表构造 | `arch/arm64/include/asm/kernel-pgtable.h` | 未证明宿主内存隔离 |
| [0003](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0003-hosted-yield.patch) | 生命周期 | 主动让出执行 | `arch/arm64/kernel/Makefile` | 旧协作点，无法证明强制停止 |
| [0004](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0004-hosted-abi.patch) | 私有协议 | Hosted 调用接口 | `arch/arm64/include/asm/hosted.h` | 只作参考，不向标准客体要求此接口 |
| [0005](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0005-hosted-machine-layer.patch) | 平台 | 机器与平台初始化 | `arch/arm64/Kconfig` | 核对设备发现及启动约定 |
| [0006](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0006-hosted-guest-death.patch) | 生命周期 | 关机、重启、panic | `arch/arm64/include/asm/hosted.h` | 部分，lifecycle.c 只验证管理事件 |
| [0007](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0007-hosted-irq-paths.patch) | 异常 | 中断入口与返回 | `arch/arm64/Kconfig` | 未验证真实异常路由 |
| [0008](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0008-hosted-boot-memory.patch) | 内存 | 启动 RAM 注册 | `arch/arm64/kernel/setup.c` | 待核对平台内存描述 |
| [0009](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0009-hosted-irq-work.patch) | Linux | 单核 irq_work | `arch/arm64/include/asm/irq_work.h` | 旧内核适配，需系统负载测试 |
| [0010](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0010-hosted-irq-stack-init.patch) | Linux | 中断栈初始化 | `arch/arm64/kernel/irq.c` | 依赖客体实现，不纳入公共接口 |
| [0011](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0011-hosted-early-page-budget.patch) | 内存 | 启动页表空间预算 | `arch/arm64/kernel/vmlinux.lds.S` | 旧布局依赖 |
| [0012](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0012-hosted-boot-console.patch) | 设备 | 早期串口 | `arch/arm64/include/asm/hosted.h` | 未测试标准串口驱动 |
| [0013](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0013-hosted-entry-probe.patch) | 调试 | 入口探针 | `arch/arm64/kernel/head.S` | 仅用于观察 |
| [0014](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0014-hosted-kconfig-isolation.patch) | 构建 | Kconfig 隔离 | `arch/Kconfig` | 旧构建约束 |
| [0015](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0015-hosted-firmware-stubs.patch) | 固件 | 关闭部分固件功能后的链接占位 | `arch/arm64/kernel/hosted.c` | 未验证 PSCI |
| [0016](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0016-hosted-4k-phys-map.patch) | 内存 | 4 KiB 物理映射 | `arch/arm64/include/asm/hosted-mem.h` | 与后续树不同，未验证多页粒度 |
| [0017](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0017-hosted-vmemmap-4k.patch) | 内存 | 4 KiB vmemmap | `arch/arm64/mm/mmu.c` | Linux 内存模型，未验证 |
| [0018](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0018-hosted-host-irq.patch) | 异常 | 物理 IRQ 交还 | `arch/arm64/include/asm/hosted.h` | 软件通知未覆盖硬件接管 |
| [0019](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0019-hosted-spin-event.patch) | 调试 | 无主动调用时的停止测试 | `arch/arm64/kernel/hosted.c` | 未验证强制停止 |
| [0020](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0020-hosted-vbar-forwarding.patch) | 异常 | 异常向量归属 | `arch/arm64/kernel/entry.S` | 未验证真实异常入口 |
| [0021](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0021-hosted-vhw-query.patch) | 平台 | 虚拟硬件可用性查询 | `arch/arm64/include/asm/hosted.h` | profiles.c 核对设备编号、查询和终止式撤销。仅限模型接口 |
| [0022](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0022-hosted-hvc-console.patch) | 设备 | 专用 HVC 控制台 | `drivers/tty/hvc/Kconfig` | 私有前端不移植 |
| [0023](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0023-hosted-physical-irq-ownership.patch) | 异常 | 物理 IRQ 归属 | `arch/arm64/kernel/entry.S` | 未验证宿主优先处理 |
| [0024](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0024-hosted-instrumentation.patch) | 调试 | 启动与系统调用标记 | `arch/arm64/kernel/hosted.c` | 不依赖客体符号 |
| [0025](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0025-hosted-ttbr0-physical.patch) | 内存 | 地址空间上下文 | `arch/arm64/include/asm/mmu_context.h` | 未验证真实地址隔离 |
| [0027](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0027-hosted-no-ipi.patch) | 多核 | 单核拒绝 IPI | `arch/arm64/kernel/smp.c` | 旧限制，结合 0037 和 0040 评估 |
| [0028](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0028-hosted-pstate-a-mask.patch) | 异常 | 异常掩码可见性 | `arch/arm64/kernel/entry.S` | 模型只有逻辑屏蔽位 |
| [0029](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0029-hosted-emuel2-exec.patch) | 执行 | 等待与固件请求 | `arch/arm64/include/asm/barrier.h` | 部分，wait.c 不含固件调用 |
| [0030](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0030-hosted-emuel2-state.patch) | 状态 | 计时、中断、特征与调试状态 | `arch/arm64/include/asm/cpufeature.h` | 部分，clock.c 和 claim.c 覆盖定时器，仅声明模型操作，未验证 GIC 或 ARM ID 寄存器 |
| [0031](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0031-hosted-state-and-local-operations.patch) | 事件 | 本地通知、限时等待、领取与完成 | `include/linux/hosted-abi.h` | 部分，wait.c 和 claim.c，不含异常返回和维护 |
| [0032](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0032-hosted-cycle-counter.patch) | 时钟 | 读取周期计数 | `arch/arm64/include/asm/timex.h` | 模型，clock.c 验证频率与负值过滤，不涉及物理计数器 |
| [0033](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0033-hosted-console-rx.patch) | 设备 | 控制台接收 | `include/linux/hosted-abi.h` | 模型，io.c 验证字节加一、空队列及队列满 |
| [0034](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0034-hosted-console-wakeup.patch) | 设备 | 控制台唤醒 | `include/linux/hosted-abi.h` | 模型，io.c 验证唤醒合并和领取，未验证客体驱动 |
| [0036](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0036-virtio-hosted.patch) | 设备 | 专用 VirtIO 传输 | `arch/arm64/include/asm/hosted.h` | 待验证标准设备互操作 |
| [0037](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0037-hosted-vcpu-events.patch) | 多核 | 每 CPU 事件和 IPI | `arch/arm64/include/asm/hosted.h` | smp-test.c 对照位图投递与领取，线程按组锁串行 |
| [0038](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0038-hosted-secondary.patch) | 多核 | 从核启动 | `arch/arm64/kernel/cpu_ops.c` | 仅逻辑上线规则，不含真实从核引导 |
| [0039](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0039-hosted-switch-pages.patch) | 内存 | 切换页映射 | `include/linux/hosted-abi.h` | 历史布局要求 |
| [0040](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0040-hosted-wfe-ipi.patch) | 多核 | 等待期间处理 IPI | `arch/arm64/kernel/hosted.c` | 验证允许领取时的优先级和其他事件保留，未运行客体中断处理器 |
| [0041](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0041-hosted-idle-rcu.patch) | Linux | 空闲期 RCU 与事件投递 | `kernel/sched/idle.c` | 未验证真实调度和 RCU |
| [0042](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0042-hosted-text-sync.patch) | 一致性 | 运行期代码同步 | `arch/arm64/kernel/jump_label.c` | 未验证多核可见性 |
| [0043](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0043-hosted-resched.patch) | Linux | 远端重新调度 | `arch/arm64/include/asm/preempt.h` | 未验证抢占延迟 |
| [0044](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0044-hosted-boot-clock.patch) | 时钟 | 启动墙上时间 | `arch/arm64/machine/time.c` | 模型，clock.c 验证只读启动样本与缺失值，不含实时 RTC |

## 最关键的交叉依赖

- 0029 的等待操作经 0031 补充限时语义，0040 又涉及 IPI。单核锁存位不覆盖 IPI。
- 0030 和 0031 区分待处理与已领取。领取会清除当前待处理位，完成只释放活动位。
  两者之间再次到期的通知必须保留。0041 进一步要求客体在合适的调度上下文处理事件。
- 旧版 0007、0018、0023 涉及物理中断归属。QMP 管理通知和套接字可读性都无法证明这些行为。
- 真机安全结论仍缺地址隔离、异常归属、失去响应时的停止能力与并发一致性证据。
  多端点测试在外部组锁下处理显式事件。公共测试范围不包括完整操作系统兼容性。
