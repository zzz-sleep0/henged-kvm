# 纯 EL1 下的 KVM 隔离责任

## vTEE 探测路径

当前实现见 [loader/vtee](../loader/vtee/README.md)。Android 14 的 6.1 和 Android 15 的 6.6 在 arm64/kvm/handle_exit.c 的 kvm_handle_wfx 中处理 WFI 陷入，硬件提供异常路由、世界切换与 Stage 2 地址约束。历史 Hosted 0019、0040 和 [等待语义](VTEE-SOURCES.zh-CN.md) 说明本地事件、IPI 与等待之间的关系。旧 translate.c 的 WFI 对应退出，dispatch.c 的等待依赖原执行器。

本次 vTEE 只在显式 KVM_RUN 时检查单个 4 字节输入。复位态 PC 按 GPA 解释，必须位于创建进程登记的内存槽中。地址缺失返回 EFAULT。服务在组锁内核验端点和代次，空闲 WFI 报告 HLT，PC 加 4。已有待处理事件返回 EAGAIN，其他指令报告 EMULATION 并保留 PC。没有原生跳转、代码发布、物理中断变更或自动陷入。测试见 [kvm-smoke.c](../loader/vtee/kvm-smoke.c)，[QMP 探测](../loader/vtee/probe.py) 全程保持暂停。通用客体执行、强制停止与地址隔离仍待解决。

## 历史执行器

Henge 通过标准 KVM 文件描述符接收原版 QEMU 的机器配置。客体 EL1 和 EL0 都是软件 vCPU 中的状态。原版 Linux、EFI 可执行文件、内核模块和用户进程共用同一条译码路径。引擎不把客体字节跳转成宿主 EL1 指令。未经实现的操作使本次运行退出，禁止回退到裸执行。

每项修改先按[显式陷入、隐式隔离和等效操作](HENGE-EL1.zh-CN.md)推导，再用本页的验收项检查实现。

## 从加载到运行

1. QEMU 分配 RAM，注册用户态内存槽并设置初始寄存器。固件可以在运行过程中加载 GRUB，GRUB 又可以从磁盘加载和解压 Linux。此时模块没有整个未来内核的静态镜像。
2. 首次进入 KVM_RUN 时，若客体 MMU 关闭，模块从入口预译直接可达的块。队列限 512 项，块最多 16 条指令，禁止跨 4 KiB 页。间接分支、异常返回及涉及初次地址空间切换的路径交给分派器。
3. 后来写入 RAM 的代码在第一次取指时翻译。每次进入块都会检查地址翻译、执行权限、虚拟地址、物理地址和指令快照。只有已译码的操作会交给 C 执行器。块链接只保存槽号，不能提供原生跳转目标。
4. 单次分片最多 32768 次计费尝试，分片末释放用户页、让出 VM 锁。MMIO 和系统事件通过标准 KVM 退出交给 QEMU。信号、immediate_exit 和调度检查限制单次连续执行。没有依赖客体主动调用的退出协议。

## 逐项检查

| 共享资源 | 硬件 KVM 的隔离来源 | 同级直接执行的问题 | 当前软件实现与验收 |
|---|---|---|---|
| PC、SP、通用寄存器、分支 | vCPU 上下文及 EL2 入口和返回 | 会进入宿主地址空间或使用宿主栈 | dbt.c 使用虚拟寄存器、受检查的取指和块槽。test-ko-dbt.c 覆盖别名、改写、间接分支、跨页和 SP |
| SCTLR、TTBR、TCR、MAIR、页表及 TLB | EL2 寄存器控制、Stage 2、VMID | 客体切换页表会夺走宿主映射 | dbt-mmu.c 遍历客体 4 KiB 页表，检查 AF、AP、PXN、UXN 和继承权限，再按 IPA 查槽。无宿主 TTBR 写入或物理 TLBI |
| RAM、ROM 和 DMA | Stage 2、内存槽、宿主页管理 | IPA 不能当作宿主物理地址 | kvm-memory.c 按创建者 mm 校验 64 个内存槽，按需固定页。写只读槽或访问空洞时只有允许的标量访存可退出到 QEMU。页固定失败不变成设备请求 |
| 异常向量、DAIF、SVC、ERET | 异常级别及 EL2 异常路由 | 会覆盖宿主异常上下文或屏蔽物理 IRQ | 虚拟 EL0t、EL1h、VBAR、ELR、SPSR、ESR、FAR 和独立的栈。客体中断屏蔽只修改 vCPU 字段。测试包含系统调用、异常返回和页错误 |
| 计时器、等待和宿主调度 | 虚拟计数器、EL2 陷入和物理中断 | 客体可能改写宿主定时器或长时间不归还 CPU | KVM_RUN 首次运行时把 100 MHz 计数器对齐到宿主单调时钟。WFE 在块内清事件位。WFI 无唤醒条件时释放 VM 锁，在截止时间、设备中断或信号到达时唤醒。仅离线测试允许按指令推进时间。test-ko-kvm.c 对比客体和宿主的等待时长，并检查等待中退出 |
| GIC、IRQ、MSI-X、ITS | 虚拟 CPU 接口、VGIC、设备中断路由 | 会更改物理中断分发和优先级 | henge/gicv3.c 和 dbt-its.c 模拟单重分发器、直接表、ITT 和 LPI。kvm-events.c 处理 IRQFD、IOEVENTFD 和 MSI 路由。每分片 ITS 最多处理 128 条命令 |
| 串口、网卡、磁盘、pflash、PCI | Stage 2 MMIO 陷入与设备模型 | 直达宿主设备会修改实际硬件 | QEMU 提供设备。模块只处理虚拟中断控制器、计时器和受限 MMIO 退出。test-ko-bus.c 与原版 QEMU 分别验证边界和端到端读写 |
| FP/SIMD、FPCR、FPSR | 浮点上下文切换与访问控制 | 直接操作会改变宿主或其他线程的寄存器 | 32 个 128 位软件寄存器，检查 CPACR。dbt-fp.c 用整数完成部分单精度和双精度运算。Unicorn 差分测试检查位结果、舍入、FPSR 和 NZCV |
| 电源、复位和 CPU 拓扑 | EL2 拦截 PSCI | 会操作物理电源或其他 CPU | 仅一个软件 vCPU。关机、复位返回 KVM_EXIT_SYSTEM_EVENT。tools/test-ko-kvm.c 覆盖退出和事件 |

## 退出请求与故障重试

两个目标 KMI 的 arm64 KVM 在 `arm.c` 返回客体前检查 `xfer_to_guest_mode_work_pending` 并处理宿主工作。旧补丁 0003 的主动让出和 0043 的客体抢占检查不能保证宿主及时拿回控制权，尤其当客体连异常向量都无法取指时。删除 `runtime.c` 的 `HOSTED_CALL_YIELD` 依赖，保留宿主调度和退出检查。客体 DAIF 不得阻止这些检查。

每分片从第 0 次开始，每 1024 次计费尝试检查一次退出请求和宿主信号。到达轮询点后，在下次分派注入中断或取指之前检查；若轮询点在块内，则在下一操作前检查。融合段和 NEON 批次不能跨过轮询点。取指异常已提交异常现场，计一次尝试，但不增加退休指令数。该间隔不代表墙钟时间，也不改变待完成 MMIO 的先后顺序。

`test-ko-bus.c` 的 `abort_exit` 在首次页表遍历时发出请求，验证连续取指异常、重复退出和恢复。`mid_block_exit` 让轮询点落在两个 ADD 之间，验证退出 PC、独立计数和恢复前改写的寄存器值。

## 换表、TLBI 和内存槽更新

两个目标 KMI 的 `arch/arm64/kvm/mmu.c` 都在 `kvm_arch_flush_shadow_memslot` 中撤销 Stage 2 映射。旧补丁 0031 和 `runtime.c` 的 TLBI 协作调用只处理客体侧的翻译同步。宿主撤销 RAM 的授权必须独立生效，即使客体从不执行 TLBI。

* 客体写 TTBR 在块末提交，值改变时刷新软件 TLB。已支持的 TLBI 变体在单 vCPU 上保守地完整刷新。下一个 PC 先走取指映射和执行权限检查，再比较链接中的 VA、IPA 和原文。相同 VA 可以保留多个译码结果，链接不授予执行权。
* `KVM_SET_USER_MEMORY_REGION` 在等待 VM 锁前增加等待者计数，拿锁后减一。其他等待者的请求仍有效。执行器在原有轮询点看到等待者就提前结束分片，走释放固定页和解锁路径。信号和 immediate_exit 优先，单独的槽请求不会向 QEMU 返回 EINTR。请求只影响调度，实际授权变化以持锁成功修改槽为准。失败的请求不改变 RAM 代际。
* 成功修改槽时 `hv_slots_changed` 更新 RAM 代际、清除独占监视器并刷新软件 TLB。即使新槽的 IPA 和内容完全相同，也要重新翻译。分片轮询间隔不保证 ioctl 完成的墙钟时间。

`test-ko-bus.c` 的 `slot_handoff` 模拟热循环中的写请求、退出优先级、移除和原址重装。`switch_root` 检查 TTBR 写后的第一条指令及 PXN 拒绝时的提交位置。这些离线测试没有模拟内核互斥锁的并发调度。

## 分片内固定页缓存

两个目标 KMI 的 `mmu.c` 通过 `user_mem_abort` 为客体 IPA 解析内存槽，通过 `kvm_arch_flush_shadow_memslot` 撤销映射。旧 0002、0025 和 0064 的页表及物理地址改写依赖原 hosted 映射布局。本模块在每次取指和普通访存时保留软件页表及内存槽校验。Henge 的块链接和软件 TLB 都不持有跨分片的宿主页指针。

固定页只在持有 VM 锁的当前执行分片有效。512 个槽组成 256 组，每组两路。按页号低八位与次低八位异或选择组，两路都检查完整 GPA 和访问方向。未获得写固定的页不能授权写入。升级写权限必须先通过内存槽权限及 FOLL_WRITE 检查，再替换同一 GPA 的原位置。新页固定成功后优先用空位，满组才轮流替换。失败时保留两路原有内容。被替换的页仍经原有延迟回收队列保护跨页操作。退出分片前释放所有固定页，撤槽后不得复用旧指针。

KVM_GET_STATS_FD 新增三个累计计数，在 KVM_ARM_VCPU_INIT 后清零。pin_acquires 统计成功固定且通过页类型检查的次数，其中 pin_upgrades 为相同 GPA 的写升级次数，pin_evictions 为满组中不同 GPA 的替换次数。分片结束统一释放不算驱逐。三个计数不能相加。它们与软件 TLB 命中计数相互独立。

`tools/test-ko-bus.c` 验证同组碰撞、第二路写升级、映射失败和轮换。`tools/test-ko-kvm.c` 在取指页连续写入两次并检查升级次数。`tools/bench-ko-paths.c` 中 load-2M-timer 与 load-timer 具有相同客体 VA、指令和 TCR，仅数据 IPA 不同，load-same-set 则将数据放在与代码相同的新缓存组。

## 从旧切换现场提炼局部操作

在 android14-6.1 和 android15-6.6 的 arm64 KVM 中，`sys_regs.c` 将 AFSR0/1_EL1 的受陷访问交给 `access_vm_reg`，CPACR_EL1 和 PAR_EL1 没有同类访问回调。未陷入时仍依赖 hyp 的寄存器上下文切换。基线 5cd1e96 的 `loader/ko-hosted/switch.S` 为这四个寄存器各留宿主和客体两份槽。同级直接写会改变运行中宿主的地址翻译结果、辅助故障现场或浮点访问权限。删除合作式切换页后，保留每 vCPU 的值和访问约束即可。

* 前端识别四个寄存器的 MRS/MSR。EL0 读写在提交前拒绝。PAR 和两个 AFSR 仅访问当前 vCPU 字段，写 PAR 不执行地址翻译或切换页表。KVM 寄存器接口与翻译操作共用同一份字段。
* CPACR 读可以留在块内。写入以 `OP_RECHECK` 结束块，先提交字段和下一 PC，再按当前 FPEN 判定后继操作。翻译块不保存上一次允许执行 FP 的决定。模块持有执行权时可在恢复前改写字段，无需清空翻译缓存。此约定不允许与正在执行的块无同步地并发写入。
* `tools/test-ko-henge.c` 的 `private_sysregs` 检查连续读写、开启 FP、撤销后重入同一后继和精确停点。默认离线路径融合三对写读和末尾两条读取，只有 CPACR 写入单独执行。用户态 A64 路径应在生成代码中执行全部九条客体操作。计数仅针对该样例中 WFI 之前的九条客体指令。

## 翻译块与模块的内部接口

Henge 与模块一起构建，允许块使用当前构建的 `struct dbt` 和 `hkvm_dbt_result` 字段偏移。这些偏移由模块编译时计算，不写入客体镜像，也不作为跨模块版本复用的 ABI。客体 BLR 只更新虚拟 LR 和 PC。局部操作不需要客体提供模块函数地址。

两个 KMI 的 hyp 上下文和旧 `switch.S` 都要保护异常现场。对 ELR、SPSR、ESR、FAR 等连续访问，前端给出字段、方向和权限，后端在当前 vCPU 上按序完成。静态执行器用 `HV_FIELD_READS` 或 `HV_FIELD_WRITES` 一次分派一组同向访问，屏蔽写仍逐项应用各自的掩码。A64 发射器继续直接生成字段访问。两条路径都禁止把需要重判的写入并进这些同向组。

整组进入前检查合并权限、断点、预算和轮询边界。任何条件不满足时，按单条顺序执行到准确的停点。禁止提前提交后续写入。测试 `context_transfers` 覆盖八条异常现场读写、组内断点后改写 ELR、混合 FP 权限、XZR 和重复目的寄存器。静态融合次数和生成段次数是执行路径计数，不能直接换算成耗时。

## 固定 CPU 标识的翻译

两个目标 KMI 的 `sys_regs.c` 通过 `access_id_reg` 和 `read_id_reg` 提供客体 CPU 的特征视图。旧 0030 对 Linux 的特征探测作过调整。这里沿用上游 Henge 的虚拟 CPU 模型思路，由模块提供统一的标识值，不需要改动 Linux 或读取物理 MIDR。

* 只对已识别的 `MRS S3_0_C0_*` 读尝试常量化。与 KVM_GET_ONE_REG 共用 `dbt_cpu_id`。值超过 32 位时不能放入当前常量字段。PFR0 依赖虚拟板配置，仍在运行时读取。未知编码和写操作保持原处理路径。以后新增依赖运行状态的 ID 时，也须排除常量化或将相关状态加入缓存键。
* 常量只是值，不授予读取权限。块命中时重新判断虚拟 EL。EL0 读取在启用异常且 VBAR 有效时注入未定义指令异常，ELR 保留原 PC，丢弃块尾并重新分派。故障只消耗预算，不计退休。普通和常量路径使用相同的注入位置。
* `test-ko-bus.c` 的 `el0_id_trap` 先在 EL1 运行，再从同一 PC 以 EL0 重入，确认下一条执行的是向量中的指令。`test-ko-kvm.c` 的 `test_stats` 通过 KVM_RUN 读 MIDR、MPIDR、MMFR0 和 ISAR0，逐项对照 KVM_GET_ONE_REG，并核对执行计数。

## 缓存选择与调试控制字段

两个 KMI 的 `sys_regs.c` 用 `access_csselr` 读写 CSSELR_EL1，用 `trap_debug_regs` 处理 MDSCR_EL1 并在写入后标记调试状态。基线 `switch.S` 为两者分别保存宿主和客体现场。Henge 的虚拟 CPU 从不向物理 CPU 安装这些值，因此不需要同步宿主的缓存选择或调试状态。

两个寄存器的 MRS 和 MSR 都使用 EL1 私有字段。CSSELR 与 KVM 寄存器接口使用同一字段，沿用本项目原有的完整写入和读回行为。上游 Henge 的 CSSELR 写入只保留低四位，本次没有移植该掩码。MDSCR 沿用原有影子状态，不提供硬件断点或单步功能。调试控制中具有独立校验的 DBGBCR 和 DBGWCR 仍走原路径。

`test-ko-henge.c` 的 `selector_and_debug` 验证两次写入和两次读取、切换到 EL0 后拒绝缓存块中的访问、重入时读取模块改写的字段。四条操作在默认执行器内为两次静态融合，用户态 A64 为一个生成段。

## CLREX 与虚拟独占监视器

两个目标 KMI 的 arm64 KVM 不为普通 CLREX 提供逐条陷入处理。基线的合作式补丁和 `switch.S` 也没有为它单独建立调用入口。它仍影响处理器的局部独占监视器，因此不能把原始指令复制到宿主执行。上游 Henge 在 `translate_one` 中调用 `HV_OP_CLREX` 辅助路径，清除软件独占地址。本实现用每个 vCPU 的 `exclusive_bytes` 表示预留是否有效。

前端接受 CLREX 的全部 16 种立即数。清零长度即可使后续独占存储失败，无需修改预留地址、客体 RAM、NZCV 或物理监视器。A64 发射器以当前模块布局生成一条 32 位字段清零指令。静态执行器可将 CLREX 与随后 B、BL、BR、BLR 或 RET 合并。分支只提交客体 PC 和必要的 LR，目标仍由分派器取指验证。块不会因 CLREX 本身提前结束。

`test-ko-henge.c` 的 `clear_exclusive` 验证两级权限、立即数、BLR x30 别名、断点前后的提交顺序和目标取指失败。`test-ko-dbt.c` 的 LDXR、CLREX、STLXR 序列验证存储失败且内存不变。

## 块边界的定时器与 GIC 重判

两个 KMI 的 `arch_timer.c` 将是否到期和中断线更新分开处理。旧 0031、0037 和 `runtime.c` 依赖事件轮询与认领。模块通过 `hv_inject_interrupt` 在分派前检查虚拟 DAIF，WFI 另行检查唤醒条件。WFE 不等待。时间和中断判断不跨块复用。

* 物理和虚拟定时器均为 vCPU 私有字段。只要至少一只启用且未屏蔽，每次检查仍读一次当前客体时钟，两个比较器共享时间戳。两者均不能拉高中断线时省略读时钟。若之前已拉高，仍需降低对应 PPI。仅在线电平改变时通知 GIC，降低电平不能清除已锁存的边沿。
* 分发器和 CPU 接口必须同时允许对应组。在没有任何可投递组时直接返回无中断，空中断组块跳过优先级处理。LPI 仍参与组 1 仲裁。保持 IAR、HPPIR、EOI、优先级和重分发器休眠语义。
* `test-ko-bus.c` 的 `timer_lines` 验证两只定时器先后到期、IRQ 与 FIQ、屏蔽后降线、边沿保持和组使能切换。`test-ko-kvm.c` 的 `test_timer_irq` 验证在 DAIFClr 后立即进入 IRQ 向量、ELR 指向下一条指令、禁用定时器和 EOI 后 ERET 不重复投递。

## 交互计时与登录

CNTVCT 和 CNTPCT 共用每个 vCPU 的计数偏移，控制和比较寄存器分别维护。KVM_SET_ONE_REG 可以重新设置计数起点。调度和 QEMU 处理设备请求期间，计数器继续随 CLOCK_MONOTONIC 前进。宿主深度休眠期间不计时。计数器与客体日历时钟相互独立。虚拟 CPU 忙碌时，中断处理和串口打印仍可能滞后。

Alpine 3.22 的 musl 在登录过程中使用 `0x6e0307df`（MOV V31.B[1], V30.B[0]）。INS 只替换目的元素，DUP 在覆盖前先读取源元素。两者都保留 CPACR 检查，访问范围限于当前软件 vCPU 的向量寄存器。test-ko-dbt.c 覆盖报错指令、寄存器重叠和非法编码，test-ko-dbt-unicorn.c 对照不同宽度和高半部清零结果。

## 新增操作的验收

每项改动记录实际指令、访问的全局状态、硬件隔离来源、同级执行的影响、软件替代方法及失败退出。纯计算需要位级验证，有副作用的指令还需要越界、权限和停止测试。最后用未改动的发行版复测最初报错的路径。

KVM_EXIT_INTERNAL_ERROR 的 data[1] 到 data[6] 依次记录客体 PC、指令字、内部原因、附加地址或值、访存故障类型和累计步数。原因枚举在 loader/ko-hosted/dbt-types.h 中。该信息只用于诊断。

## 范围

当前仅针对可信镜像在测试设备上验证。未提供硬件 Stage 2、完整 Arm ISA、所有系统寄存器语义、完整浮点异常陷入、SMP、实时迁移或长期页固定所需的 MMU notifier 协议。并发重映射、主动恶意客体及完整 KVM 兼容性尚未验收。解码成功不能证明软件隔离与硬件隔离等价。

## 按执行路径统计一次完整启动

使用已验证的匹配模块，在加载时传入可选参数 `profile=1`。默认关闭。计数属于本次 vCPU 初始化之后的执行，重新执行 KVM_ARM_VCPU_INIT 时重置。最后一个 VM 引用释放时，模块将汇总和非零的逐条执行类别写入内核日志。只记录累计次数和释放进程的 PID，不记录客体地址、寄存器值或内存内容。测试结束后卸载本次加载的模块。

保存这次运行对应的 `henge-profile pid=` 行，使用同一构建的源码树解释操作编号。可在单次 QEMU 退出后按其 PID 过滤本次日志，避免混入以前的测试。

```sh
dmesg | grep "henge-profile pid=$QEMU_PID " > run.profile
python3 tools/henge-profile.py < run.profile
```

`total` 等于 `fused`、`neon`、`generated`、`fallback`、`exits` 五项之和。`local` 是其中访问局部状态的子集，不能再相加。`fallback` 包含正常的单条访存、分支和系统操作，并不表示执行失败。每一个已完成的逐条操作只归属一个类别。取指失败和未退休的异常重试不计入，已完成的 MMIO 和等待单独计入 `exits`。工具校验分类和总数，拒绝不完整的统计。类别占比按次数计算，不等于 CPU 时间占比。

## GKI 翻译块与 A64 发射

两个目标 KMI 都没有为本模块接入可执行代码发布器。初始化 vCPU 时从只读模块参数选择策略，默认跳过原生段规划、机器码发射和放置。保留解码、FP 权限掩码、静态融合、逐条路径和每条边的取指权限检查。槽位复用时清零生成代号。代码缓冲区仍按原布局保留。

加载模块时指定 `emit_a64=1` 可测量原有发射成本。该参数只允许向不可执行存储写入机器码，不改变页权限。用户态 A64 测试仍单独验证生成段的执行语义。模块内的 `emitted_words` 统计发射量，实际运行量以 `generated_steps` 为准。

`KVM_GET_STATS_FD` 增加两个累计量，随 vCPU 初始化清零。`dispatches` 只统计执行循环取得有效块的次数，含随后遇到退出的块，排除预译和取指失败。`decoded_ops` 累加每次翻译得到的操作数，包含预译和重复翻译。分母非零时，`total_steps / dispatches` 表示每次调度平均退休量，`decoded_ops / translations` 表示平均解码块长。两者均不能直接推算宿主 CPU 时间。

## 单 vCPU 的陷入筛选

对照 Android 14/6.1 与 Android 15/6.6 的 `arch/arm64/kvm/handle_exit.c`、旧补丁 0029/0031/0040、`runtime.c` 和原版 Henge 的 `translate_one`。两套 KMI 的 WFE 路径有让出给其他 vCPU 的用途。旧合作式 ABI 把 WFE 和 SMC 都交给模块，原引擎对 WFE 使用等待辅助函数，允许 EL1 的 HVC 返回后继续同一块。这里只为单 vCPU、仅 HVC #0 提供 PSCI 的外部总线选择下列行为。没有启用物理固件或真实等待指令。

| 行为 | 必须生效的结果 | 是否离开执行循环 |
|---|---|---|
| SEV、SEVL、WFE | 前两者置位，WFE 清位，无事件也允许立即完成。保留正常预算轮询，独立无总线测试仍使用 WFE 让出 | 否 |
| EL1 HVC 查询、未知服务、SMC | 查询读虚拟能力，未支持的调用返回全宽 −1，推进 PC | 否，允许继续当前块 |
| SVC、BRK、EL0 HVC/SMC | 进入客体同步向量。SVC 保存下一条 PC，BRK 和未定义指令保存当前 PC，后两者不退休 | 仅切换客体控制流 |
| WFI | 已有唤醒条件时继续，否则释放 VM 锁等待唤醒或取消 | 仅实际等待时回到模块，不向 QEMU 提交等待 |
| 地址空间切换、TLBI、DAIF 解屏蔽、ERET | 使旧映射失效或重新检查权限和中断 | 正常情况只重选客体后继块 |
| 外部 MMIO、关机、重启 | 模块能消费的事件本地完成，其余由设备模型或虚拟机生命周期接口完成 | 未消费的 MMIO 和系统事件返回 QEMU |

预算耗尽、信号、停机请求以及不支持的编码或宿主映射错误另行处理。不能用正常服务返回值掩盖实现错误。多 vCPU 或引入真实阻塞的 WFE 前须重新验证事件唤醒和调度。只读写状态的指令仍必须遵守 EL、FPEN、UMA 和地址权限。

`test-ko-bus.c:local_calls` 同时检查事件消耗、单次分派、关机后指令未执行、异常向量、ESR、ELR 和退休数。`test-ko-kvm.c` 通过 KVM_RUN 和 ONE_REG 验证相同边界。

## A64 COPY 的执行入口

原版 Henge 的 `core/translate.c:translate_copy` 只替换被入口占用的寄存器。这里保留 `hv_gpr_fields`、`hv_field_reg` 和 `hv_field_set`，在已有整数编码白名单内采用相同的操作数选择。先绑定 x4 到 x15 中的同名寄存器，再分配冲突操作数。MOVK 和 BFM 读旧目的值，XZR 和虚拟 SP 分开。原版入口把客体 SP 作为运行栈，旧合作式 `switch.S` 依赖约定的栈与异常交接。两个目标 KMI 的 EL2 隔离条件在同级 EL1 不成立，故保留宿主栈、x18 和返回地址。普通访存仍依赖客体地址解析与权限检查。

`tests/offline` 在 AArch64 默认启用 `HENGE_NATIVE_A64`，由 `henge/run-user.c` 在用户进程中发布 W^X 代码并整段进入。运行前继续检查权限、预算、停点和代码代号。指定 `NATIVE_A64=0` 可回到可移植执行器。测试 `direct_copy` 验证连续四个原样指令字、临时寄存器驱逐和合并写入，`tests/upstream/check.py` 对照原版入口逐块检查架构状态。

Android 14/6.1 和 Android 15/6.6 的目标 Module.symvers 均未导出 module_alloc、set_memory_x、set_memory_rox 或 execmem_alloc。当前模块没有可用的 W^X 发布器。构建检查拒绝把 POSIX 用户态入口链接进模块。启用诊断发射也不改变这个限制。

## 定时器和中断账本

单 vCPU 的 `henge/ledger.h` 定义一份 `hv_ledger`。模块的 ONE_REG、异常入口、定时器、中断控制器、设备中断和翻译器共用这份数据。它由 vCPU 持有，初始化时清空，再设置初始 DAIF 和 GIC 状态。离线串口、闪存和磁盘仍属于设备模型。多 vCPU 时须重新划分共享的分发器与每 CPU 状态。

两套 KMI 的 `arch_timer.c` 分别判断到期和更新中断线。旧 0031 允许替换未认领的定时事件，不能把重设闹钟当成 EOI。原版 Henge 的 `sysreg.c:el0_allowed` 按 CNTKCTL 的第 8、9 位分别检查虚拟和物理定时器。

* 前端按运行时权限检查客体访问。EL0 没有定时器权限时，带异常支持的虚拟板按目标内核 `asm/esr.h` 的 SYS64 格式填写 ESR，ELR 指向原指令，进入客体同步向量。缓存复用不保留旧授权。原版的通用 undefined 处理在此改为区分定时器访问。
* 翻译器把 CNTKCTL 和两组 CVAL 读写、CTL 写入变成定宽字段操作。CNTKCTL 写保留低 10 位，CTL 写仅保留 ENABLE、IMASK。写 CVAL 或 CTL 后重判中断。TVAL 依赖当前计数，CTL 读取现场计算 ISTATUS，均不固化在翻译结果里。
* 运行期间，拥有此 VM 的进程可以通过 KVM_SET_ONE_REG 改写 TIMER_CNT、TIMER_CVAL、PTIMER_CVAL、TIMER_CTL、PTIMER_CTL。其他寄存器继续返回 EBUSY。模块取 VM 锁后才改写，可能等当前分片结束，不承诺在任意一条指令中间抢写。客体下一次合法写入仍可改变值。
* WFI 等待释放 VM 锁。改写只通知等待方重新计算截止时间，不伪造 IRQ。延后截止时间不会直接结束等待。客体执行、快照读取和外部写入均受同一把 VM 锁保护。

`test-ko-bus.c:timer_ledger` 检查全宽值、掩码、重入、撤权与重置。`test-ko-kvm.c:test_timer_access` 和 `test_timer_override` 分别检查客体异常和并发改写。
