# vTEE 内核服务加载与设备测试

[整机设计](../../docs/VTEE-ARCHITECTURE.zh-CN.md) · [状态机](../../tests/vtee/) · [诊断接口](api.h)

本目录独立构建 `henged_vtee.ko`。模块注册模式为 0600 的 misc 设备 `/dev/henged-vtee`，仅接收显式测试事件。没有原生客体入口、物理 IRQ 操作或自动加载逻辑，默认不注册 `/dev/kvm`。请使用这里的 Makefile。仓库根目录默认目标仍属于其他后端。

## 最新验证结果

在 Android 14 ARM64 设备使用 QEMU 11.1.4，测试模块 SHA-256 为 `07009fb9e7b098a8d99e6537fb915ebe7bd4eb99923984cd2b163489d8a4e8a4`。DDK 与 GKI 的 42 项 CRC 均匹配。499 个已安装模块提供 41 项独立参考，缺少 __mmdrop，严格本机预检仍会返回非零。实际按正常策略加载成功，测试完成后引用归零、模块和两个节点已回收。

| 测试 | 观察结果 |
|---|---|
| 系统与 VM 文件描述符 | 两者均通过 QEMU 必选的 7 项查询。内存和事件通知的限制见下文 |
| KVM_CAP_DEVICE_CTRL | 标准 TEST、创建、HAS/GET/SET 和关闭流程。仅有私有诊断时钟 HV_DEV_CLOCK，未声明内核 VGIC |
| ARM vCPU | 首选目标、初始化、77 个寄存器的枚举与读写回环、IRQ/FIQ 独立电平、虚拟定时器反馈 |
| KVM_CAP_INTERNAL_ERROR_DATA | 一条 WFI 空闲退出，另两条未支持指令分别返回自己的四个字节，PC 未推进。移除内存后返回 EFAULT |
| QMP | none 和 virt 都使用用户态中断控制器、单 vCPU、显式 KVM 和 -S，query-kvm 返回 enabled 与 present 均为 true |
| 带磁盘的严格 KVM 测试 | QMP 确认 KVM 已启用。恢复后报 kvm run failed Bad address，PC=0。未到达固件启动或客体登录 |

[探测脚本](probe.py) 需要已加载的探测模块，使用 `kvm_probe=1`，并在设备上确认标准节点归属。QEMU 指向可执行文件。以下命令从仓库根目录执行，脚本不会加载模块或回退到 TCG。

~~~sh
make -C loader/vtee CC=clang test kvm-smoke control
loader/vtee/kvm-smoke
loader/vtee/smoke --device
python3 loader/vtee/probe.py --qemu "$QEMU" --machine none
python3 loader/vtee/probe.py --qemu "$QEMU" --machine virt
~~~

[寄存器表](regs.c) 保存虚拟状态，MPIDR 来自端点编号，计数器由模型时钟加端点偏移得到。当前只支持不带额外特性的通用 ARMv8 初始化。测试覆盖单 vCPU 的 QEMU 初始化，尚未证明任意多核拓扑或未列出的系统寄存器可用。

[运行入口](kvm.c) 每次最多从复位态地址读取一个 A64 字。能取到且为 WFI 时调用 [vTEE 等待逻辑](service.c)，空闲端点报告 KVM_EXIT_HLT，有待处理输入则返回 EAGAIN。其他指令报告 KVM_EXIT_INTERNAL_ERROR。下一步应独立核对复位向量处的只读 pflash 映射和内存槽覆盖，不能仅凭 PC=0 推定失败原因。即使映射成功，现有诊断路径也无法运行通用固件。

## 离线准备

需要支持外部模块构建的 ARM64 Android 14 6.1 DDK，包含 Module.symvers、配置、vmlinux、可在构建机运行的 modpost 与 resolve_btfids，以及 Clang、LLVM、pahole 和 Python 3。KDIR 指向输出树。默认读取 KDIR/source/android 下的 abi_gki_aarch64.stg，可以用 GKI 指定所在目录。

在仓库根目录执行以下命令。所有目标都不会插入模块。

~~~sh
make -C tests/vtee CC=clang check check-core
make -C loader/vtee CC=clang test
make -C loader/vtee KDIR="$KDIR" KMI=android14-6.1 verify
~~~

在 Android 14 目标机上，若具备构建环境，可以直接执行整套预检。

~~~sh
make -C loader/vtee CC=clang KDIR="$KDIR" KMI=android14-6.1 preflight
~~~

仅需重查已构建的文件时，运行 `python3 loader/vtee/preflight.py`。它只读检查当前内核配置、加载开关、同名设备和已安装模块的 CRC。需要可读的 /proc/config.gz 与本机模块目录。缺少参考值时会报告未覆盖符号。与已安装模块一致只能说明导入符号有相同版本记录，不能判断签名信任、SELinux 授权或运行时行为。

## 模块如何持有状态

- [module.c](module.c) 每次独立 open 创建一个组，最后一个文件引用释放时关闭。dup 共享同一组。四槽用尽返回 ENOSPC。模块只提供文件绑定、存储、同步与用户内存复制。[服务接口](service.h) 只声明池与句柄的类型，模块按服务返回的大小分配零初始化存储，通过 vt_service_open、vt_service_dispatch、vt_service_close 管理会话。模块注册失败会释放池，正常卸载先注销设备再释放池。
- 文件私有数据保存宿主选定的句柄。一个互斥锁串行化分配、组审计、事件交付和释放。用户内存复制在锁外完成。没有后台线程。
- [service.c](service.c) 通过 `vt_service_open` 统一定义诊断机器的端点数、时钟和设备集合。每组八个逻辑端点，初始仅端点 0 在线，时钟为显式推进的 1 GHz 模型。离线与设备入口共用该配置。服务在每次交付前检查组状态。异常组退役时返回 EIO，旧句柄随后返回 ENODEV。组复位次数取自端点 0。除 HV_INFO 外，调用方都要提供事件产生时的 epoch，过期返回 ESTALE。不要给老输入补填最新 epoch。
- [Kbuild](Kbuild) 通过三个独立编译单元复用 tests/vtee 中的核心、拓扑和实例源码。测试 main、套接字和 QMP 适配器不会链接进模块。

## 诊断请求与结果

当前仅面向 64 位本机测试。HV_IOCTL 使用固定 32 字节结构，输入 status 必须为零。HV_INFO 返回在线位图和当前 epoch。HV_REQUEST 使用 [事件编号](../../tests/vtee/vtee.h) 与单个整数参数。其他操作的 event 必须为零。HV_START、HV_INPUT、HV_IPI、HV_CLAIM_IPI、HV_TICK 指定目标端点。HV_PAUSE、HV_RESUME、HV_RESET、HV_REVOKE 使用端点 0 管理整组。

先检查 ioctl 返回值，再读模型 status 和 value。输出缓冲区复制失败时，操作可能已经提交。遇到 EFAULT 不要自动重放有副作用的请求。测试程序的两个模式共用断言，离线模式直接调用分派函数，设备模式经真实文件描述符调用 ioctl。

## 2026-12-24 首次真机记录

测试源码为 [9aa7477](https://github.com/zzz-sleep0/henged-kvm/commit/9aa747726b8fa4a91e23bcce6d50be44aa6a7aa1) 的诊断模块和 smoke。测试前已校验本地包 SHA-256。设备运行 6.1.157-android14-11-o-g7cdd565ce1ed，模块构建版本为 6.1.166-dirty。已安装模块覆盖 15/15 项导入符号 CRC。SELinux 保持 Enforcing，内核正常接受了此未签名模块。结果仅适用于本次设备和构建。

| 阶段 | 实测 |
|---|---|
| 加载 | henged_vtee 进入 Live，字符设备 /dev/henged-vtee 为 root:root 0600，本轮设备号 10:93 |
| 设备测试 | smoke --device 输出 PASS kernel device ioctl，覆盖下方第 3 项所列事件 |
| 回收 | 描述符关闭后 refcnt 为 0，正常卸载后模块与设备节点均消失 |
| 日志 | 卸载后检查最近 150 行内核日志，未匹配 henged、BUG、WARNING、Oops 或 panic。内核 tainted 值前后均为 4612 |

模块 SHA-256 为 05fc5384ab80d39779fce3f06a9c1f15db048213a761529bc099e3d8233f218c。仅完成一轮显式事件测试，未验证并发压力、KVM_RUN 或客体执行。

## 服务配置统一后的复测

模块 SHA-256 为 a927112a95701c9ff15615d0105757404d7b946ef75dd1050db01ab2712c874a。离线分派与真机 ioctl 均通过，两个独立实例的启动端点和从端点均读回 1 GHz。关闭后引用计数为 0，卸载后模块和节点均消失。

## 会话边界复测

本地模块 SHA-256 为 9cbab24c7ef22a43964c64919cdaed9e864f1bb179a854f61cfec76813727ca5。设备测试复制第一个描述符，写入 TLS 后关闭原描述符，副本仍能读回 42，独立打开的第二个实例读回 0。关闭最后一个副本再打开，新实例读回 0。原有 ioctl 用例通过，模块引用计数回到 0，卸载后节点消失。

## 复测流程

仅在可恢复的授权测试设备上按设备正常的模块加载策略进行。若内核拒绝，保留原始错误及内核日志，核对构建树、签名和授权条件。

1. 加载前保存模块散列、内核版本与预检输出。确认没有同名模块或节点。
2. 加载后确认模块已注册、设备节点与访问权限正确。运行 `loader/vtee/smoke --device`。设备路径失败时程序会直接退出，不会回退到离线分派。
3. 唯一的设备成功标志是 `PASS kernel device ioctl`。测试覆盖两次独立打开、非法请求、定时器、屏蔽、从核复位、迟到输入、暂停恢复、撤销及另一组的 IPI 和控制台数据。
4. 测试结束关闭所有描述符，按正常流程卸载，检查模块和节点消失并复核内核日志。出现异常停止测试。即使通过也只表明显式事件服务完成一轮设备测试。

## 从独立 qcow2 启动 Alpine

[control.c](control.c) 打开一个独立的诊断会话，读取在线端点、软件能力和时钟。[boot.py](boot.py) 使用 QMP 管理另一个进程中的 QEMU。它先请求 vTEE 改变会话状态并核验结果，再给 QEMU 发送对应命令，检查 QMP 的运行状态。两个进程没有共享 vCPU、寄存器、内存或中断源。这个测试只验证管理操作和完整磁盘引导。

准备原版 QEMU、qemu-img、匹配的 EDK2 固件和变量文件、Alpine ARM64 系统盘。以下命令在仓库根目录运行。将路径变量指向对应文件，WORK 指向一个新的测试目录，诊断模块已按上文流程加载。不要直接复用正在写入的系统盘。

~~~sh
make -C loader/vtee CC=clang control
mkdir -m 700 "$WORK"
"$IMG" convert -f qcow2 -O qcow2 "$SOURCE" "$WORK/alpine.qcow2"
"$IMG" compare -f qcow2 -F qcow2 "$SOURCE" "$WORK/alpine.qcow2"
"$IMG" check "$WORK/alpine.qcow2"
python3 -u loader/vtee/boot.py --qemu "$QEMU" --code "$CODE" --vars "$VARS" \
    --disk "$WORK/alpine.qcow2" --out "$WORK/tcg" --accel tcg
~~~

固件代码只读，变量文件复制到独立目录，磁盘用临时写层，禁用网络。启动只提供 SCSI 磁盘，没有外置内核或 initramfs。检查 uart 中的 EDK2 启动记录和 console 中的 Linux、挂载根分区、OpenRC 及登录提示。到达提示后测试暂停和恢复，再通过 QMP quit 结束进程，临时写入随之丢弃。不会登录或执行客体命令。测试适配本地 Alpine 串口配置，其他系统可能需要新的启动判据。

将最后一行换成以下参数可单独测试系统的 KVM 路径。

~~~sh
    --disk "$WORK/alpine.qcow2" --out "$WORK/kvm" --accel kvm
~~~

两个模式均使用单一加速器。必须检查 query-kvm 的 enabled 字段，present 只能证明 QEMU 编译了 KVM 支持。即使其他系统提供 /dev/kvm 并通过测试，也需要额外证明其实现归属。开启探测模式时，诊断会话和 KVM_CREATE_VM 各自占用同一池中的一个独立实例。诊断会话的能力位不能代替 KVM_CHECK_EXTENSION。

## 可选的 KVM 探测模式

默认加载仅有诊断节点。测试设备没有现成 KVM 时，可在正常加载流程中加上模块参数 `kvm_probe=1`。若标准节点或 misc 次设备号已被其他实现占用，保留原实现。模块初始化失败时撤销本次诊断注册。不要同时加载旧模块。

[入口实现](kvm.c) 使用标准 KVM 次设备号 232。设备打开和 ioctl 均检查 CAP_SYS_ADMIN。虽然注册时指定了 0600，本次 Android 设备实际将 /dev/kvm 设置为 0666，SELinux 标签为 kvm_device。不能依赖节点的文件模式作为唯一访问限制。

| 文件描述符 | 已实现 | 资源归属 |
|---|---|---|
| 系统 | KVM_GET_API_VERSION、KVM_CHECK_EXTENSION、默认类型 KVM_CREATE_VM、KVM_GET_VCPU_MMAP_SIZE | 打开系统节点不占用 vTEE 槽位 |
| VM | KVM_CHECK_EXTENSION、KVM_CREATE_VCPU、KVM_SET_USER_MEMORY_REGION、KVM_IOEVENTFD | 分配一个 vTEE 会话，服务确定端点数，适配层记录已分配 ID |
| vCPU | 独立运行页、ARM 初始化和寄存器同步，immediate_exit 返回 EINTR，未初始化返回 ENOEXEC | 创建描述符不启动端点，关闭 VM 描述符后仍保留会话，最后一个引用释放时归还 |

编译和预检后，从仓库根目录单独执行设备测试。需要空闲的四槽实例池。

~~~sh
make -C loader/vtee CC=clang kvm-smoke smoke
loader/vtee/kvm-smoke
loader/vtee/smoke --device
~~~

[标准接口测试](kvm-smoke.c) 检查 API 12、系统和 VM 级查询、vCPU ID 以及描述符引用。保留 vCPU 并关闭父 VM 描述符，再打开三个诊断会话，下一台 VM 应收到 ENOSPC。关闭 vCPU 后仍有共享映射时，VM 槽位仍被占用。解除最后的映射后再创建 VM 应成功。该测试针对当前探测阶段，增加能力时需要同步调整预期。

早期 ARM64 探测构建的模块 SHA-256 为 6a5d430b5842f5459fdba6c5defd836c966eba524c9962df105c86ec2351b981。20 项 CRC 一致，两套设备测试通过。QEMU 11.1.4 严格使用 KVM 启动时在 QMP 握手前报告 `kvm does not support KVM_CAP_USER_MEMORY`，尚未执行固件。测试后引用数归零，卸载后两个节点均消失。

## 内存槽登记与主机符号核对

旧树 loader/ko-hosted/kvm-memory.c 的 henge_set_slot 依赖旧执行器的 hv_slots_changed。只有在实际消费者能按契约访问内存并处理映射变化后，才可声明相应能力。

[ram.c](ram.c) 为每台 VM 提供 64 个槽位，默认 40 位客体物理地址范围。适配器持有创建进程的 mm 引用，核对调用方和地址范围，按宿主页大小登记。当前仅接受 flags 为零的区域。移动时保持原用户地址和长度，改变大小需要先删除。查找结果只在持有者串行访问期间有效，登记不固定用户页。

已在 Android 14 设备上用 [kvm-smoke.c](kvm-smoke.c) 验证标准 KVM_SET_USER_MEMORY_REGION 的登记、移动、删除、合并重建、两个 VM 独立管理同一 GPA、不同进程地址空间拒绝操作。测试后模块引用归零，节点回收。[ram-test.c](ram-test.c) 另外在用户态验证地址查找和独立缓冲区读写。在仅有登记功能的历史构建中，KVM_CAP_NR_MEMSLOTS 返回 64，KVM_CAP_USER_MEMORY 为 0。后续实测见下节。

设备预检可单独执行 `python3 loader/vtee/preflight.py --kdir "$KDIR"`。每行给出符号、CRC、导出类别和本机已安装模块中的参考计数。CRC 不一致和缺少参考记录都会以非零状态退出，错误信息分别报告。模块 375c01fd96c2229bb4099d34b74fedfd4c30c3a5b016dd79a95248df9485593d 通过 21 项构建树与 GKI 核对，本机 499 个模块覆盖 20 项，__mmdrop 缺少本机交叉参考，实际正常加载成功。

## 历史记录：共享运行页阶段

本地测试模块 `ded438048eb9ca0cc11f35f18840bcceb8395a571271c8f84e8b934e3d86a022` 通过 32 项 DDK 和 GKI CRC 核对。设备上 499 个已安装模块可交叉核对 31 项，仍缺 __mmdrop 的独立参考，严格本机预检仍返回非零。实际加载、两套设备测试和卸载完成。

| 操作 | 数据路径 | 验证范围 |
|---|---|---|
| RAM | VM fd 收到 HV_MAILBOX，按 GPA 查找一个槽中的 32 字节请求，复制到内核，交给 vTEE，再写回同一位置 | 两台 VM 相同 GPA 的 TLS 独立。移动后旧地址失效，删除后拒绝访问。复位会保留映射并更新事件代次 |
| MMIO | 标准 KVM_IOEVENTFD 维护每 VM 路由，HV_MMIO_WRITE 将测试写入交给 [notify.c](notify.c) | 验证 datamatch、撤销、重复注册、独立通知和长度为零的路由匹配 1、2、4、8 字节写入 |
| vCPU | 系统查询运行页大小，vCPU fd 以 MAP_SHARED 映射偏移 0 的单页 | 同一 vCPU 映射共享，另一 vCPU 独立。请求立即退出返回 EINTR，普通调用返回 EOPNOTSUPP。保留映射会延长父 VM 的生命周期 |

内存槽更新与路由操作按 VM 串行化。内核不在持有互斥锁时复制用户内存。请求在途时槽位更新返回 EBUSY。调用方须保持用户区有效，独占请求缓冲区直到返回。写回复制失败可能发生在状态提交之后，不能自动重放。诊断协议定义见 [api.h](api.h)，不要求任何客体实现它。

**能力标志仅用于探测构建的接口实验。** 内存登记、删除、合并重建和两种 IOEVENTFD 查询返回 1。注册和撤销走标准 ioctl，实际读写和通知来源仍为诊断请求，尚未验证从客体 CPU 指令到这些后端的通路。不要据此判断完整 KVM 兼容性。

此阶段的 QEMU 11.1.4 严格探测停在 KVM_CAP_INTERNAL_ERROR_DATA。后续构建的错误数据与设备控制验证见本文开头。
