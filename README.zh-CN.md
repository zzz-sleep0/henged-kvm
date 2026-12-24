# henged-kvm · vTEE v10

[English](README.md) · 简体中文

**接手开发从 [tests/vtee/](tests/vtee/) 开始。** 这里是新架构的完整 C11 原型。先跑一次定时器测试，再沿着一次事件读代码，就能开始贡献。无需 root、内核模块、客体镜像或 QEMU。

项目的长期目标是在没有可用 EL2 的 ARM64 平台上，让原版 QEMU、固件和未经修改的客体系统协同运行。我们希望通过标准接口定义虚拟硬件行为，避免依赖某个 Linux 版本的函数地址、私有结构偏移或二进制特征码。

**当前交付的是用户态事件模型。** 它能处理调用方明确提交的事件。真实客体如何产生完整的事件流、宿主如何保持控制、内存和异常如何隔离，都还没有验证。vTEE 是项目代号，v10 是模型版本。不能据此认定已经具备硬件 TEE、同 EL1 安全隔离或原生执行性能。

## 整机怎么分工

[架构设计与事件时序](docs/VTEE-ARCHITECTURE.zh-CN.md) · [原始资料与源码对照](docs/VTEE-SOURCES.zh-CN.md) · [42 份补丁审计](docs/VTEE-HOSTED-AUDIT.zh-CN.md)

设想让宿主内核和客体内核都在 EL1，普通计算直接交给 CPU。需要改变虚拟硬件状态时，只让客体看到属于它的效果。例如，客体关中断之后，宿主仍能处理设备输入，vTEE 保留客体的待处理通知，等客体解除屏蔽再呈现。这个弱隔离方案面向可信客体实验，性能和控制能力都需要实测。

| 目标组件 | 负责什么 | v10 进度 |
|---|---|---|
| 原版 QEMU | 配置机器、分配 RAM、提供固件镜像和设备模型，通过 KVM UAPI 管理 VM | 独立测试能读取 QMP 生命周期通知 |
| 宿主内核模块 | 提供 /dev/kvm，管理 VM、vCPU、内存槽和调度，把事件交给正确实例 | 用户态模拟实例选择与生命周期，尚未接通 KVM_RUN |
| 模块内的 vTEE | 解释请求，按能力更新客体私有的虚拟硬件状态，返回结果和就绪原因 | 已实现显式事件的 C11 状态机 |
| 原版 EDK2 与客体 OS | 从启动开始使用同一套虚拟硬件，无需安装客体代理 | 尚未验证如何完整取得同步操作 |

目前能跑通的链路是 **测试调用方 → 指定实例或端点 → vTEE → 返回值与状态快照**。接手时先区分事件来源、状态语义和执行恢复这三个问题。下面的定时器测试覆盖其中的状态语义。

## 第一次运行

在支持 pthread 的 Linux 或 Termux 环境准备 Clang 和 GNU Make，从仓库根目录执行：

~~~sh
cd tests/vtee
make CC=clang check-claim
make CC=clang check
~~~

第一条测试应通过 48 组定时器领取与完成用例。第二条运行本地回归，覆盖事件顺序、真实本地套接字、设备权限、多端点通信和故障恢复。**后续命令都在 tests/vtee 目录执行。**

## 一次事件怎样走完新架构

以定时器为例。客体正在处理第一次到期事件时，第二次到期了。此时如果用一个布尔值同时表示“有事件”和“正在处理”，第一次处理结束时就可能把第二次通知清掉。

~~~text
调用方选择目标实例或逻辑端点
          │
          ├─ vt_submit()       发出请求
          ├─ vt_tick()         推进逻辑时间
          └─ vt_console_push() 输入字节
                       │
                       ▼
              实例私有状态 vtee.c
                       │
          ┌────────────┴────────────┐
          ▼                         ▼
   vtee_reply 本次结果       vt_report() 状态快照
~~~

1. [claim.c](tests/vtee/claim.c) 的 `due()` 设置比较值并推进时间，产生待处理事件。
2. [vtee.c](tests/vtee/vtee.c) 的 `VT_CLAIM_TIMER` 领取当前事件，记录正在处理的状态。
3. 再次设定并到期后，`timer_active` 和 `timer_pending` 可以同时成立。
4. `VT_COMPLETE_TIMER` 只结束上一次领取。第二次通知仍可投递。测试还会检查另一个实例不能完成这次领取。

这个例子说明了架构分工。调用方负责事件来源、目标选择、时间推进和串行化。核心负责判断操作是否允许、更新私有状态和返回结果。核心没有后台轮询线程，也不依赖指令翻译器。标准 KVM 接口与实际执行环境的连接仍是后续工作。

## 按任务找代码

| 想改什么 | 从哪里读起 | 最小验证命令 |
|---|---|---|
| 事件参数、返回值与设备权限 | [vtee.h](tests/vtee/vtee.h)、[vtee.c](tests/vtee/vtee.c) 的 `required()` 和 `vt_submit()` | `make CC=clang check-profiles` |
| 定时器和等待期限 | [clock.c](tests/vtee/clock.c)、[wait.c](tests/vtee/wait.c) | `make CC=clang check-clock check-wait` |
| 外部输入、实例销毁后迟到的数据 | [io.c](tests/vtee/io.c)、[instances.c](tests/vtee/instances.c) | `make CC=clang check-io` |
| 逻辑 vCPU、IPI 和整组复位 | [smp.c](tests/vtee/smp.c)、[smp-test.c](tests/vtee/smp-test.c) | `make CC=clang check-smp` |
| 故障诊断与异常组退役 | [smp.c](tests/vtee/smp.c) / [health.c](tests/vtee/health.c)、[smp.h](tests/vtee/smp.h) | `make CC=clang check-health` |
| 计算何时需要看见事件 | [flow.c](tests/vtee/flow.c) 的正确路径与故意延迟的对照 | `make CC=clang check-flow` |

四槽实例管理器和八端点组是两套独立测试模型。当前没有实现“四台虚拟机各跑八个物理核心”。组内调用由外部锁串行化。

## 接下来做什么

**建议第一个 PR 处理复位前排队、复位后才到达的输入。** 当前 [io.c](tests/vtee/io.c) 的 `delayed_io()` 已验证关闭并重开实例的情况。普通复位会保留句柄代次，外部队列如何处理仍由调用方决定。

1. 先写一条失败用例。把字节 A 排入外部队列，在读取前复位同一实例，复位完成后再发送 B。
2. 在适配器中明确复位边界和旧输入的处理约定。保留正常暂停与恢复期间已经排队的输入。
3. 验收时证明新会话只收到 B、另一个实例完全不受影响，并记录旧输入被丢弃的原因。这个设计提议尚未实现。

后续优先处理两项工作：

- **统一实例与端点的生命周期。** 先写清复位、关机、撤销和槽位复用分别影响哪些端点。测试至少覆盖从核发起复位、待处理 IPI 和另一个健康实例。
- **补充跨实现的语义证据。** 从 [42 份补丁审计](docs/VTEE-HOSTED-AUDIT.zh-CN.md) 选择一项未覆盖行为，写出输入、预期状态、拒绝条件与反例。只有行为范围一致时才做差分对照。Linux 专用启动和调度细节保留为兼容性记录。

## 提交前验证

~~~sh
make CC=clang check
make prepare-release
make CC=clang check-release
python3 report.py --skip-qmp
~~~

`prepare-release` 准备 Hosted Linux v0.3.0 的参考文件，优先使用本地缓存和 Git 历史，缺失时从固定提交下载并校验散列。差分测试需要 Python 3、Git 和 sha256sum。报告还需要 llvm-nm 和 llvm-size。跳过 QMP 时整体结果为 `partial`。

如有 AArch64 QEMU 和 EFI 固件，运行完整报告：

~~~sh
QEMU=/path/to/qemu-system-aarch64 BIOS=/path/to/code.fd python3 report.py
~~~

结果写入 `.build/report/acceptance.md` 和 `.build/report/acceptance.json`。QMP 测试使用无磁盘的 TCG 实例，验证暂停、恢复、复位和退出通知。提交时说明实际运行了哪些测试、跳过了哪些，以及行为与参考实现有哪些差异。

[架构设计与验证边界](docs/VTEE-ARCHITECTURE.zh-CN.md) · [接口说明与版本记录](tests/vtee/README.md) · [历史后端文档](https://github.com/zzz-sleep0/henged-kvm/blob/8df27091b9e61faa243d6ba4725bb096ddf346a0/README.zh-CN.md) · [许可证](COPYING)
