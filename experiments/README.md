# 同级虚拟化的早期实验

这里保留了 [用户态原型](sparse-henge/)、[幽灵内存](el1ghost2/)、[页表遍历](el1walk/)、[异常入口](el1exc/) 和 [MMIO](el1mmio/) 等独立实验。各目录中的 `kr` 链接共用 [主线里的 KallRecon 源码](../el1kvm/kr/)。不同实验的 Kbuild 输出会写入同一目录，避免并行构建这些独立模块。

[离线测试](../el1kvm/tests/check.py) 读取其中的指令常量，与汇编测试数据逐字比较，无需加载实验模块。[原始验证记录](../RESEARCH.zh-CN.md) 解释了每项实验的目的和观测边界。当前内核模块请从 [el1kvm](../el1kvm/) 构建。
