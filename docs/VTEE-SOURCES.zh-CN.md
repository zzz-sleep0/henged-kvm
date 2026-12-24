# vTEE 开发原始资料与源码对照

[架构与时序](VTEE-ARCHITECTURE.zh-CN.md) · [逐文件审计](VTEE-HOSTED-AUDIT.zh-CN.md) · [测试说明](../tests/vtee/README.md)

## 先找原来的请求和响应

以 Hosted Linux Guest v0.3.0 的 [项目说明](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/README.zh-CN.md) 和 [补丁顺序](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/docs/PATCH-SERIES.md) 为起点。下表固定在提交 `5b1ce8d`。先从补丁读出客体需要观察的结果，再从 [ABI 编号与参数](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/abi/hosted-abi.h#L69-L155) 找对应宿主处理逻辑。最后一列给出可以检查这项行为的模型或测试。各行覆盖程度不同。

| 要回答的问题 | 客体侧原始补丁 | 宿主侧原始实现 | v10 对照与边界 |
|---|---|---|---|
| 哪些设备可见，撤销后还能访问吗 | [0021-hosted-vhw-query](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0021-hosted-vhw-query.patch) | [vhw.c](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/vhw.c) 的 hosted_vhw_revoke | [profiles.c](../tests/vtee/profiles.c) 检查能力和拒绝结果，设备号不等于设备实现 |
| 哪些操作只需要改变端点状态 | [0029-hosted-emuel2-exec](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0029-hosted-emuel2-exec.patch) [0030-hosted-emuel2-state](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0030-hosted-emuel2-state.patch) [0031-hosted-state-and-local-operations](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0031-hosted-state-and-local-operations.patch) | [runtime.c](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/runtime.c) 的请求分派 | [vtee.h](../tests/vtee/vtee.h) 与 [test.c](../tests/vtee/test.c) 只定义所选事件，未覆盖完整 EL1 系统状态 |
| 周期计数与启动时间怎样返回 | [0032-hosted-cycle-counter](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0032-hosted-cycle-counter.patch) [0044-hosted-boot-clock](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0044-hosted-boot-clock.patch) | [时钟与定时器](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/events.h#L18-L36) 和 [runtime.c](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/runtime.c) | [clock.c](../tests/vtee/clock.c) 检查频率、换算与边界，模型时钟不回绕 |
| 为什么领取通知不能顺便读走字节 | [0033-hosted-console-rx](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0033-hosted-console-rx.patch) [0034-hosted-console-wakeup](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0034-hosted-console-wakeup.patch) | [io.c](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/io.c) 的 hosted_io_claim_rx 与 hosted_io_rx | [claim.c](../tests/vtee/claim.c) 和 [io.c](../tests/vtee/io.c) 分别看状态与真实套接字输入 |
| 定时器领取后再次到期怎么办 | [0037-hosted-vcpu-events](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0037-hosted-vcpu-events.patch) | [领取与完成](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/events.h#L38-L60) | [claim.c](../tests/vtee/claim.c) 区分 active 与 pending |
| 本地事件、IRQ、超时如何影响等待 | [0019-hosted-spin-event](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0019-hosted-spin-event.patch) [0040-hosted-wfe-ipi](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0040-hosted-wfe-ipi.patch) [0041-hosted-idle-rcu](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0041-hosted-idle-rcu.patch) | [就绪判断与预算](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/events.h#L62-L110) | [wait.c](../tests/vtee/wait.c) 检查唤醒条件，Linux RCU 策略留在原系统 |
| 次级端点如何启动，重复 IPI 如何合并 | [0038-hosted-secondary](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0038-hosted-secondary.patch) [0040-hosted-wfe-ipi](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0040-hosted-wfe-ipi.patch) [0043-hosted-resched](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0043-hosted-resched.patch) | [vm.h](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/loader/ko-hosted/vm.h#L154-L182) 的发送与领取 | [smp-test.c](../tests/vtee/smp-test.c) 验证逻辑端点，未启动物理次级 CPU |

原系统里有些补丁是为了让特定 Linux 配合宿主运行。例如 [入口](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0001-hosted-entry.patch)、[0020-hosted-vbar-forwarding](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0020-hosted-vbar-forwarding.patch) 和 [0025-hosted-ttbr0-physical](https://github.com/zzz-sleep0/henged-kvm/blob/5b1ce8d6321b36019e7382593b3193b6807720c0/patches/0025-hosted-ttbr0-physical.patch) 涉及启动、异常或地址空间。它们指出了整机还必须回答的问题。不能从这些补丁推断 v10 已经能接管相应硬件行为。

## 如何复核证据

[下载脚本](../tests/vtee/reference.py) 与 [SHA-256 清单](../tests/vtee/hosted-0.3.sha256) 固定了 42 份补丁和 5 份参考文件。表中额外链接的历史源码供阅读。首次准备缓存需要访问原仓库。

~~~sh
make -C tests/vtee prepare-release
make -C tests/vtee CC=clang check-release
~~~

[Makefile](../tests/vtee/Makefile) 的 `check-release` 在 wait、claim、clock、profiles 和 smp 测试中启用 `HOSTED_REFERENCE`。只有实际调用参考函数并比较输出的断言属于差分证据。完整补丁集做了文件校验和职责审计，未作为整台客体运行。`check-hosted` 使用另一份基线，不能替代这里的版本复核。

## 整机接口以什么为准

| 设计决策 | 原始文档 | 接手时应产出的记录 |
|---|---|---|
| QEMU 如何创建和运行 VM | [Linux 6.12 KVM API](https://docs.kernel.org/6.12/virt/kvm/api.html) | 按 system、VM、vCPU fd 记录请求、参数、返回值、退出原因和销毁顺序 |
| 能向用户态承诺什么 CPU 能力 | [arm64 vCPU features](https://docs.kernel.org/6.12/virt/kvm/arm/vcpu-features.html) | 分开记录 KVM 能力、vCPU 初始化选项与客体可见特性。模型的 VT_CPU_CAPS 仅是软件位图 |
| 机器有哪些设备，谁提供引导内容 | [QEMU virt](https://www.qemu.org/docs/master/system/arm/virt.html) 与 [arm64 Linux 启动协议](https://docs.kernel.org/6.12/arch/arm64/booting.html) | 固定 QEMU 版本、机器类型、固件与镜像，列出启动所需资源。Linux 启动协议只约束这个测试客体 |
| 管理事件到底证明了什么 | [QMP 参考](https://www.qemu.org/docs/master/interop/qemu-qmp-ref.html) | 对照 [qmp.py](../tests/vtee/qmp.py) 与 [lifecycle.c](../tests/vtee/lifecycle.c)，分别记录 QEMU 已发生的动作和模型响应 |

新增一项行为时，请在变更说明中给出原始依据、输入来源、状态所有者、允许和拒绝时的可见结果，以及另一实例不受影响的测试。没有原始对应项时，明确写出这是新设计和选择它的原因。
