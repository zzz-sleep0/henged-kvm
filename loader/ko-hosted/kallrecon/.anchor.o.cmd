cmd_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o := clang-18 -Wp,-MMD,/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/.anchor.o.d -nostdinc -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include -I./arch/arm64/include/generated -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include -I./include -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi -I./arch/arm64/include/generated/uapi -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi -I./include/generated/uapi -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h -D__KERNEL__ --target=aarch64-linux-gnu -fintegrated-as -Werror=unknown-warning-option -Werror=ignored-optimization-argument -mlittle-endian -DKASAN_SHADOW_SCALE_SHIFT= -Qunused-arguments -fmacro-prefix-map=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/= -D__ASSEMBLY__ -fno-PIE -fasynchronous-unwind-tables -DKASAN_SHADOW_SCALE_SHIFT= -g -gdwarf-4  -DMODULE  -c -o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.S 

source_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o := /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.S

deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o := \
    $(wildcard include/config/RETHUNK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h \
    $(wildcard include/config/CC_VERSION_TEXT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h \
    $(wildcard include/config/CPU_BIG_ENDIAN) \
    $(wildcard include/config/BOOGER) \
    $(wildcard include/config/FOO) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/linkage.h \
    $(wildcard include/config/ARCH_USE_SYM_ANNOTATIONS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h \
    $(wildcard include/config/DEBUG_INFO_BTF) \
    $(wildcard include/config/PAHOLE_HAS_BTF_TAG) \
    $(wildcard include/config/HAVE_ARCH_COMPILER_H) \
    $(wildcard include/config/CC_HAS_ASM_INLINE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stringify.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/export.h \
    $(wildcard include/config/MODVERSIONS) \
    $(wildcard include/config/HAVE_ARCH_PREL32_RELOCATIONS) \
    $(wildcard include/config/MODULES) \
    $(wildcard include/config/TRIM_UNUSED_KSYMS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/linkage.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/assembler.h \
    $(wildcard include/config/ARM64_RAS_EXTN) \
    $(wildcard include/config/KPROBES) \
    $(wildcard include/config/KASAN_GENERIC) \
    $(wildcard include/config/KASAN_SW_TAGS) \
    $(wildcard include/config/ARM64_VA_BITS_52) \
    $(wildcard include/config/ARM64_PA_BITS_52) \
    $(wildcard include/config/FUJITSU_ERRATUM_010001) \
    $(wildcard include/config/QCOM_FALKOR_ERRATUM_E1041) \
    $(wildcard include/config/PREEMPTION) \
    $(wildcard include/config/ARM64_BTI_KERNEL) \
    $(wildcard include/config/MITIGATE_SPECTRE_BRANCH_HISTORY) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/export.h \
    $(wildcard include/config/64BIT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative-macros.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/bits.h \
  arch/arm64/include/generated/asm/cpucaps.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/insn-def.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/brk-imm.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-bug.h \
    $(wildcard include/config/DEBUG_BUGVERBOSE) \
    $(wildcard include/config/GENERIC_BUG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-extable.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/gpr-num.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-offsets.h \
  include/generated/asm-offsets.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cpufeature.h \
    $(wildcard include/config/ARM64_PAN) \
    $(wildcard include/config/ARM64_SW_TTBR0_PAN) \
    $(wildcard include/config/ARM64_SVE) \
    $(wildcard include/config/ARM64_SME) \
    $(wildcard include/config/ARM64_CNP) \
    $(wildcard include/config/ARM64_PTR_AUTH) \
    $(wildcard include/config/ARM64_PSEUDO_NMI) \
    $(wildcard include/config/ARM64_MTE) \
    $(wildcard include/config/ARM64_DEBUG_PRIORITY_MASKING) \
    $(wildcard include/config/ARM64_BTI) \
    $(wildcard include/config/ARM64_TLB_RANGE) \
    $(wildcard include/config/ARM64_PA_BITS) \
    $(wildcard include/config/ARM64_HW_AFDBM) \
    $(wildcard include/config/ARM64_AMU_EXTN) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cputype.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/hwcap.h \
    $(wildcard include/config/COMPAT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/hwcap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/sysreg.h \
    $(wildcard include/config/BROKEN_GAS_INST) \
    $(wildcard include/config/ARM64_4K_PAGES) \
    $(wildcard include/config/ARM64_16K_PAGES) \
    $(wildcard include/config/ARM64_64K_PAGES) \
    $(wildcard include/config/KASAN_HW_TAGS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-tags.h \
  arch/arm64/include/generated/asm/sysreg-defs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/debug-monitors.h \
    $(wildcard include/config/HAVE_HW_BREAKPOINT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/errno.h \
  arch/arm64/include/generated/uapi/asm/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno-base.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/types.h \
    $(wildcard include/config/HAVE_UID16) \
    $(wildcard include/config/UID16) \
    $(wildcard include/config/ARCH_DMA_ADDR_T_64BIT) \
    $(wildcard include/config/PHYS_ADDR_T_64BIT) \
    $(wildcard include/config/ARCH_32BIT_USTAT_F_TINODE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/types.h \
  arch/arm64/include/generated/uapi/asm/types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/int-ll64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/int-ll64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/esr.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/memory.h \
    $(wildcard include/config/ARM64_VA_BITS) \
    $(wildcard include/config/KASAN_SHADOW_OFFSET) \
    $(wildcard include/config/KASAN) \
    $(wildcard include/config/VMAP_STACK) \
    $(wildcard include/config/DEBUG_VIRTUAL) \
    $(wildcard include/config/ZONE_DMA) \
    $(wildcard include/config/ZONE_DMA32) \
    $(wildcard include/config/EFI) \
    $(wildcard include/config/ARM_GIC_V3_ITS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sizes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/page-def.h \
    $(wildcard include/config/ARM64_PAGE_SHIFT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/memory_model.h \
    $(wildcard include/config/FLATMEM) \
    $(wildcard include/config/SPARSEMEM_VMEMMAP) \
    $(wildcard include/config/SPARSEMEM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pfn.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/insn.h \
    $(wildcard include/config/ARM64_LSE_ATOMICS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/build_bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler.h \
    $(wildcard include/config/TRACE_BRANCH_PROFILING) \
    $(wildcard include/config/PROFILE_ALL_BRANCHES) \
    $(wildcard include/config/OBJTOOL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/rwonce.h \
    $(wildcard include/config/LTO) \
    $(wildcard include/config/AS_HAS_LDAPR) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/rwonce.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/ptrace.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/ptrace.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/sve_context.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/page.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/getorder.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pgtable-hwdef.h \
    $(wildcard include/config/PGTABLE_LEVELS) \
    $(wildcard include/config/ARM64_CONT_PTE_SHIFT) \
    $(wildcard include/config/ARM64_CONT_PMD_SHIFT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/thread_info.h \
    $(wildcard include/config/SHADOW_CALL_STACK) \

/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o: $(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o)

$(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/anchor.o):
