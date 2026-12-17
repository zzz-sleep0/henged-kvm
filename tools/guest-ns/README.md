# Hosted Guest 命名空间回归

测试使用独立的 ARM64 SquashFS 盘，里面只有静态链接的测试 init 和空目录。现有 initramfs 按正常路径装载系统盘。测试不挂载原 Arch 盘，不修改原登录配置。仅在已验证的 ARM64 EL1 测试机上运行，Guest 与宿主共享 EL1。

## 运行

在 ARM64 Linux 开发环境安装静态 libc 和 squashfs-tools 后，从仓库根目录运行

    sh tools/guest-ns/build.sh /tmp/ns.squashfs
    sh tools/guest-ns/run.sh /path/to/verified-machine /tmp/ns.squashfs

第二条在匹配的宿主上以 root 运行，测试前停止其他 Hosted VM。machine 目录需有 kernel、checksums、hosted、hosted_guest.ko 和 input。使用打包好的测试盘时，把 run.sh 和 ns.squashfs 放到手机 root 私有的可写目录。在该目录执行以下命令，默认使用 /data/local/tmp/hl/machine

    sh run.sh

脚本启动 VMM，检查 16 轮结果，停止 Guest 并卸载本次加载的模块。日志放在脚本所在目录下的 result.*。如提示模块忙，先看状态，不要强制卸载。

## 断言

每轮外层 Guest PID 1 先将工作进程放入 cgroup v2 的 /test，清除附加组，降为 UID/GID 1000 并重新执行测试程序。该步骤让映射文件归属于普通用户进程。随后工作进程自己创建 userns，写入单个 UID、GID 映射并禁用 setgroups。内部 UID 0 只映射到外部 UID 1000。

工作进程创建新的 PID、mount、UTS、IPC、network、time 和 cgroup 命名空间，在 fork 前设置单调时钟偏移。子进程成为 PID 1，重新挂载 proc，确认八个 namespace ID 与外层不同，验证 cgroup 路径从 /test 变成 /，修改主机名、挂载 tmpfs、创建 SysV 消息队列、开启 lo，并回收退出码为 42 的子进程。两条管道同步内外检查，外层在子进程退出前确认状态独立。最后移除空的测试 cgroup。

验证范围限于 Guest 内核和最小用户态。没有测试 Arch 登录账户策略、容器运行时、外网连通性、cgroup 资源限额或 EL1 对宿主的安全隔离。
