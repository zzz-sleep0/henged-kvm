# vTEE 内核服务加载与设备测试

[整机设计](../../docs/VTEE-ARCHITECTURE.zh-CN.md) · [状态机](../../tests/vtee/) · [诊断接口](api.h)

本目录独立构建 `henged_vtee.ko`。模块注册模式为 0600 的 misc 设备 `/dev/henged-vtee`，仅接收显式测试事件。无客体入口、物理 IRQ 操作或自动加载逻辑，不占用 `/dev/kvm`。请使用这里的 Makefile。仓库根目录默认目标仍属于其他后端。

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

- [module.c](module.c) 每次独立 open 创建一个组，最后一个文件引用释放时关闭。dup 共享同一组。四槽用尽返回 ENOSPC。模块只提供文件绑定、存储、同步与用户内存复制。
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

## 复测流程

仅在可恢复的授权测试设备上按设备正常的模块加载策略进行。若内核拒绝，保留原始错误及内核日志，核对构建树、签名和授权条件。

1. 加载前保存模块散列、内核版本与预检输出。确认没有同名模块或节点。
2. 加载后确认模块已注册、设备节点与访问权限正确。运行 `loader/vtee/smoke --device`。设备路径失败时程序会直接退出，不会回退到离线分派。
3. 唯一的设备成功标志是 `PASS kernel device ioctl`。测试覆盖两次独立打开、非法请求、定时器、屏蔽、从核复位、迟到输入、暂停恢复、撤销及另一组的 IPI 和控制台数据。
4. 测试结束关闭所有描述符，按正常流程卸载，检查模块和节点消失并复核内核日志。出现异常停止测试。即使通过也只表明显式事件服务完成一轮设备测试。
