# Hosted 显示设计草案 · 常驻扫描输出与可选观察者

当前实验版已实现独立显示进程、窗口重接与静态帧回放。下文保留原设计基线。真实 release 仍会限制缓冲区复用，尚未实现完全独立于 Android 的翻页时序。

## 硬件契约

给定相同的 Guest 提交、渲染完成时间与虚拟时钟，观察者出现、消失或卡住，均不得改变 connector、模式、CRTC、虚拟帧序和翻页完成条件。只有 Guest 的 modeset、blank 或 VM 生命周期可以改变相应设备状态。静止时继续产生按需 VBlank，保留当前帧，不伪造新的提交。没有显示窗口时无须给 Android 提交事务。

## 从代码定位耦合点

| 位置 | 当前行为 | 设计约束 |
| --- | --- | --- |
| [0050](../patches/0050-hosted-scanout.patch)、[0052](../patches/0052-hosted-vblank.patch) | DRM 定时器已独立。plane 更新发 FLIP 后轮询 STATUS，hosted_finish_flip 在确认后交付事件 | 保留一套 Guest 时钟。不能再加一套 VMM 60 Hz 定时器 |
| [display.c](../vmm/display.c) | present 在无连接时立即推进，有连接时 progress 等新 latch 和前帧 release。超时 4 秒或收包失败可进入 fail_display。display_idle 回放会改写 front.release | 消除观察者对 STATUS 的依赖。回放仅增加读引用 |
| [machine.c](../vmm/machine.c) | display_idle 影响 net_poll 超时 | 观察者回调独立唤醒，不能依靠新翻页、网络包或 500 ms 重连轮询回收 |
| [surface.c](../vmm/android/surface.c)、[JNI](../vmm/android/vdrm-view.c) | App 注册 setBufferWithRelease 和 setOnComplete | 让独立于 Activity 的常驻 Android 后端持有回调，App 只提供窗口 |
| [0051](../patches/0051-hosted-scanout-allocation.patch)、[GBM](../guest/gbm/hosted.c)、[gpu.c](../vmm/gpu.c) | in_use 控制 DMA-BUF 导出，Mesa 导入 BO，display_held 仅拦截再次 import_external | 持有 FD 只保证内存存在。相同 BO 可被再次写入，无须重新导入 |

参考 VDRM 的 vdrm_misc_release 分离连接资源与池，但不照搬 DISPL 全部改 FREE。参考 anland v6.2 的 services/waylandbridge/awl_sc.cpp 中 sc_detach_internal 和自持引用的事务上下文。窗口消失时只清理 Android 层，已提交事务继续收尾。

## 分开记录三个事实

1. 虚拟输出由 Guest DRM 定序。VMM 保存 VM 代次、输出代次、已提交帧和当前扫描帧。FLIP 先登记候选，STATUS 只确认虚拟设备已接受。由 Guest 在实际翻页完成点发布带序号的生效通知，VMM 才向观察者公布新 front。需核对 DRM 事件路径，在旧帧可被重写之前关闭其新增读权限。不能从中断持锁路径同步调用用户态。若采用异步通知，先在接受下一次提交时封闭旧帧新借用，通知空档内新观察者等待生效通知。初次 modeset 不能阻塞等待尚未开启的 vblank。旧协议没有此通知，需协商新能力。
2. 每次观察提交单独记录 (pool_generation, slot, frame_serial, view_generation, submission_id)。同一静态帧可多次展示。借用前原子验证当前帧并取得读权，提交前失败可回滚，提交结果不明则隔离。release 回调附带 fence 时等待成功信号才撤销该次读权。过期回调可结清自己的旧账，不得释放新借用。latch 仅用于统计。超时、EOF、窗口销毁和 fence 错误均不能充当释放证明。
3. Android 后端存活期跟随 VMM。窗口可用时按最新帧取样，最多保留一个未借用的待展示序号，跳过中间帧。窗口消失时停止取样，撤下 Android 图层并继续收取旧回调。禁止发送 Guest blank、重置 serial 或调用 display_drain。重接时主动读取最新有效帧，无需等待桌面重绘。后端自身死亡单独处理，未知引用禁止跨 VM reset 复用。

## 零拷贝的必要条件

反例：A 正在被 Android 读取，Guest 翻到 B 后收到完成事件，合成器立即复用 A。即使池里还有 C、D，已有的 A 映射仍指向原内存。强制归还会撕裂，等 release 才完成翻页又会让观察者控制 Guest。

因此不能只删除 progress 的等待。固定映射、任意长外部读取、生产者可无等待重写同一地址，三者无法同时保证。优先验证以下两项，均通过后才允许启用独立零拷贝观察。

- 在通用分配和渲染路径跟踪 BO 身份、首次写入、复用与回收，验证能否在生产者选取下一块可写存储之前排除借出槽位。覆盖已有 GPU 映射、CPU 写和显式选定 framebuffer 的提交。仅 GBM 创建时分配、仅拦截 KGSL import 或延迟 OUT_FENCE 均不充分。若合成器固定选 A，必须证明能够安全换绑其全部视图，且旧 GPU 工作已完成，否则判定该路径不支持无阻塞借用。
- 若能换槽，设生产者独立运行所需最小物理槽数为 P，外借上限为 R，物理池至少 P+R，旧窗口残留也计入 R。必须在取读权前预留生产者容量。达到上限只跳过观察提交。需实测替换当前 Android 帧所需并发额度，不能让旧帧等新帧提交而新帧等旧帧释放。当前 [固定三槽](../abi/hosted-pool.h) 未证明有余量。旧引用永久不释放时有限池无法保证无限次即时重接。

若不能证明安全换槽，保留现有实验路径并明确限制，独立模式只运行虚拟输出，不向外借出不安全的帧。不默认引入拷贝。真正的独立快照需要额外复制，另行决策。

## 建议实现顺序与验收

1. 先加只读跟踪，关联 Guest commit、vblank、BO 写入、Android 提交与实际 release。用原版 Weston 和 KWin 验证 A→B→A，重点查长期导入后再次写入。无法观测首次写入的场景标为未证明。
2. 单独验证常驻 Bionic 后端能从 App 接收可用的 Surface，跨 Android 进程持有事务回调。现有 Gralloc 分配助手会退出，不能直接承担此职责。验证应用被杀后仍收到真实 release，记录设备 API 和权限限制。
3. 用 [test-display.c](../vmm/test-display.c) 增加可控时钟、乱序回调和永不触发的 fence。相同输入跑无窗口、正常显示、反复退出三组，比较虚拟事件序列。断言读写重叠为零、观察者错误不返回 ESHUTDOWN、旧代回调不污染新代。保留旧 ABI 的故障测试。
4. 前述安全条件成立后再联调新协议。真机在静止桌面、连续动画、提交未回调三个时点杀 App 并重开，验证无 hotplug、无额外 modeset、无需新提交即可看到静止帧、动态画面跳到最新帧。分别测试 Guest 主动关屏、重启和后端死亡，检查 FD、隔离槽数和内存上限。Guest 补丁由 GitHub CI 构建。

## 第一项实验 · 映射复用

在运行 VMM 的进程环境设置 HOSTED_TRACE_SCANOUT=1，按同一进程的 stderr 顺序匹配 scan-map import、flip、untrack。token 包含 VM epoch 和槽号，mapping 是该后端成功导入的递增编号。flip 表示请求被接受，token=0 表示关闭输出。untrack 表示 VMM 结束跟踪，不保证硬件已释放。日志同步写入，不能用于性能测量。

test-gpu.c 的 Gralloc 模拟用例在映射 1 存活期间提交 A→B→A→关闭，再释放并重新导入 A 得到映射 2。只模拟 A 的 KGSL 导入和无窗口翻页，未执行 GPU 写入。此用例证明协议允许复用。实机仍需对照 Mesa 的渲染目标和提交时序，不能据此解除旧帧的写保护。
