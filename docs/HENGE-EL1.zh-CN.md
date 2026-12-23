# 从 KVM 的隔离责任推导 Henge 翻译

本表使用两个本地 DDK 中的 arch/arm64/kvm，分别为 android14-6.1 和 android15-6.6。下文的 hosted 指基线 5cd1e96。Henge 路径以 qemu-acce-test 的 5424d7b 中 0001-henge-engine.patch 的 engine/core 为准。旧补丁编号沿用该基线的最终序列。

每一行先确认陷入条件和硬件隐含的保护，再回到同级执行时失去的保护。表内的目标需要由代码和测试分别证明。单纯能启动不能证明这张表已覆盖整个架构。

| 操作 | KVM 显式处理 | KVM 隐式隔离及纯 EL1 的缺口 | 旧 hosted 两端与 Henge 依据 | 本项目应生成的等效操作与验收 |
|---|---|---|---|---|
| WFI、WFE、带时限的 WFx | HCR.TWI/TWE 条件陷入，handle_exit.c 的 kvm_handle_wfx | 物理 IRQ 和调度可把执行权交回宿主。同级执行硬件等待可能阻塞宿主 | 0029、0031、0040 和 runtime.c 等待路径，translate_one 的 WAIT | 单 vCPU 的 WFE 消耗本地事件并继续。WFI 在无唤醒条件时有界等待，验证取消和超时。未声明 WFxT 时拒绝其编码 |
| HVC、SMC、PSCI | handle_hvc、handle_smc、psci.c | EL2 持有固件调用边界。宿主电源和物理 CPU 不归客体 | 0029 的 SMCCC 封装、runtime.c 和 Henge 的 EXCEPTION | EL1 的 HVC #0 查询在块内返回，未支持的服务和 SMC 返回 −1。关机与重置提交 KVM 系统事件。EL0 的调用注入未定义指令异常 |
| TPIDR_EL0、TPIDRRO_EL0、TPIDR_EL1、CONTEXTIDR、SP_EL0 | 大多不逐条陷入。部分 VM 寄存器有条件陷入 | hyp/include/hyp/sysreg-sr.h、hyp/entry.S 保存和恢复 TLS、每 CPU 基址和栈。同级借用会污染宿主线程或 current | 0030、0031 和 switch.S 的双份上下文，translate_sysreg_inline 与 put_load_field/put_store_field | 直接读写当前 vCPU 固定字段。EL0 只允许 TLS 和只读 TLS 的合法方向。验收 XZR、双实例和跨 EL 缓存复用 |
| VBAR、ELR、SPSR、ESR、FAR、CurrentEL | sys_regs.c 按寄存器和运行模式选择陷入 | EL2 拥有独立异常上下文和返回状态。客体不能覆盖宿主向量、异常返回地址或栈 | 0007、0028、0031、switch.S、runtime.c 的 VBAR 校验及 translate_sysreg_inline | VBAR 写入对齐至 2 KiB。异常和返回只使用虚拟现场。CurrentEL 按虚拟级别生成常量。验收读回、异常向量、权限和停止位置 |
| DAIF、NZCV、异常路由 | 普通 EL1 DAIF 更新无需每次陷入 | HCR.IMO/FMO/AMO、独立 PSTATE 与 EL2 返回保证宿主仍能接收事件。直接写 DAIF 会屏蔽物理中断 | 0007、0028、0037 的逻辑中断、runtime.c 的 IRQ_SET 和 translate_msr_inline | 在局部字段执行掩码读改写。可能解屏蔽时必须在下一条指令前重判事件。NZCV 归 vCPU。验收待决 IRQ、EL0 权限和标志保持 |
| SCTLR、TTBR、TCR、MAIR、TLBI、普通访存、取指和 MMIO | access_vm_reg 按陷入策略处理，Stage 2 缺页交 kvm_handle_guest_abort | Stage 2、VMID 及内存槽限制每一次访问，普通 LDR/STR 也依赖它。同级直接执行会把客体地址当宿主地址 | 0002、0025、0031、0042、ram.h、runtime.c，Henge 的 mmu.c、translate.c 的 TLB 和 memop.c | 客体 VA 按虚拟权限解析为 IPA，按内存槽检查，MMIO 返回 QEMU。换表、改权限、改代码和撤槽须重查，禁止向宿主安装客体页表 |
| 计数器、定时器、GIC、ITS 和设备事件 | arch_timer.c、vgic 和 sys_regs.c 按配置陷入 | 虚拟计数偏移、中断接口和物理 IRQ 独立。同级不能改宿主比较器和 GIC | 0030、0032、0037、0044、events.h 和 Henge gicv3.c | 每 vCPU 的计数偏移、截止时间和中断状态。设备模型交给 QEMU。测 WFI 时长、IRQFD、MSI 和 EOI |
| 整数、SP、分支、PC 相对寻址 | 普通算术不陷入 | hyp/entry.S 切换通用寄存器和异常返回现场。Henge 原入口使用的客体 SP 不能成为宿主内核栈，分支目的依赖 Stage 2 | 0031、0039、switch.S，translate_copy、hv_gpr_fields、translate_one | 原生计算重命名寄存器，客体 SP、x18、LR 作为数据。分支只提交客体 PC，目标重查。测重叠寄存器、SP/XZR、跨页、断点、步数 |
| FP、AdvSIMD、FPCR、FPSR | handle_no_fpsimd、fpsimd.c 和 CPTR_EL2 按需切换 | 浮点上下文归运行中的 vCPU。同级不能占用当前线程的向量寄存器或继承宿主 FPCR | 0030、switch.S 的 FPSIMD 切换以及 translate_one 的浮点许可 | 检查虚拟 CPACR 和 EL，受限借用内核 SIMD 上下文，读写 vCPU 的向量和标志。测禁用、别名、跨任务及与独立执行结果对照 |
| PMU、调试、扩展、未分配编码 | debug.c、pmu-emul.c、sys_regs.c、handle_exit.c | 特性过滤和异常级别隔离。同级漏掉一条就可能触碰宿主硬件 | 0030、0032 和 Henge classify.c | 仅开放明确实现的虚拟状态。未声明的扩展不得走通用 COPY，检查拒绝位置和无副作用 |

6.6 有嵌套虚拟化的 ERET 处理，不能据此断言普通 EL1 到 EL0 的 ERET 一定陷入 EL2。两套内核对本项目的共同要求是隔离返回上下文和异常路由。

## 入口与提交

QEMU 提交入口时，固件还没有从磁盘加载整个 Linux。预译只触及当时已可达且能合法取指的块。GRUB、解压后的内核、后加载模块及用户程序在首次取指时经过相同的前端。每个块的权限取决于运行时虚拟 EL、CPACR 和地址空间。预译不得写入 vCPU 的架构状态。撤销权限、重映射和覆盖原文后，旧链接不能继续授权执行。

客体 ABI 中没有 BLR 桩、共享宿主入口或要求打补丁的内核。局部操作的结果写回私有字段。需要等待、重新验证地址空间、注入异常或联系 QEMU 时才进入对应边界。能否发布新生成的机器码还取决于宿主提供的受保护可执行内存接口。
