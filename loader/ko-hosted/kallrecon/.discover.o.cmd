cmd_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o := clang-18 -Wp,-MMD,/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/.discover.o.d -nostdinc -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include -I./arch/arm64/include/generated -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include -I./include -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi -I./arch/arm64/include/generated/uapi -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi -I./include/generated/uapi -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h -D__KERNEL__ --target=aarch64-linux-gnu -fintegrated-as -Werror=unknown-warning-option -Werror=ignored-optimization-argument -mlittle-endian -DKASAN_SHADOW_SCALE_SHIFT= -Qunused-arguments -fmacro-prefix-map=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/= -Wall -Wundef -Werror=strict-prototypes -Wno-trigraphs -fno-strict-aliasing -fno-common -fshort-wchar -fno-PIE -Werror=implicit-function-declaration -Werror=implicit-int -Werror=return-type -Wno-format-security -std=gnu11 -mgeneral-regs-only -DCONFIG_CC_HAS_K_CONSTRAINT=1 -Wno-psabi -fasynchronous-unwind-tables -mbranch-protection=pac-ret -Wa,-march=armv8.5-a -DARM64_ASM_ARCH='"armv8.5-a"' -ffixed-x18 -DKASAN_SHADOW_SCALE_SHIFT= -fno-delete-null-pointer-checks -Wno-frame-address -Wno-format-truncation -Wno-format-overflow -Wno-address-of-packed-member -O2 -Wframe-larger-than=2048 -fstack-protector-strong -Wno-gnu -Wno-unused-but-set-variable -Wno-unused-const-variable -fno-omit-frame-pointer -fno-optimize-sibling-calls -ftrivial-auto-var-init=zero -fno-stack-clash-protection -fsanitize=kcfi -Wvla -Wno-pointer-sign -Wcast-function-type -Werror -Wimplicit-fallthrough -fno-strict-overflow -fno-stack-check -Werror=date-time -Werror=incompatible-pointer-types -fno-builtin-wcslen -Wno-initializer-overrides -Wno-sign-compare -Wno-pointer-to-enum-cast -Wno-tautological-constant-out-of-range-compare -Wno-unaligned-access -Wno-cast-function-type-strict -Wno-enum-compare-conditional -g -gdwarf-4 -mstack-protector-guard=sysreg -mstack-protector-guard-reg=sp_el0 -mstack-protector-guard-offset=1592 -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/../../abi -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes  -fsanitize=array-bounds -fsanitize=local-bounds -fsanitize-undefined-trap-on-error  -DMODULE  -DKBUILD_BASENAME='"discover"' -DKBUILD_MODNAME='"hosted_guest"' -D__KBUILD_MODNAME=kmod_hosted_guest -c -o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.c  

source_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o := /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.c

deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o := \
    $(wildcard include/config/X86_64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h \
    $(wildcard include/config/CC_VERSION_TEXT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h \
    $(wildcard include/config/CPU_BIG_ENDIAN) \
    $(wildcard include/config/BOOGER) \
    $(wildcard include/config/FOO) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h \
    $(wildcard include/config/DEBUG_INFO_BTF) \
    $(wildcard include/config/PAHOLE_HAS_BTF_TAG) \
    $(wildcard include/config/HAVE_ARCH_COMPILER_H) \
    $(wildcard include/config/CC_HAS_ASM_INLINE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_attributes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-clang.h \
    $(wildcard include/config/ARCH_USE_BUILTIN_BSWAP) \
    $(wildcard include/config/CLANG_VERSION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/compiler.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/module.h \
    $(wildcard include/config/MODULES) \
    $(wildcard include/config/SYSFS) \
    $(wildcard include/config/MODULES_TREE_LOOKUP) \
    $(wildcard include/config/LIVEPATCH) \
    $(wildcard include/config/STACKTRACE_BUILD_ID) \
    $(wildcard include/config/ARCH_USES_CFI_TRAPS) \
    $(wildcard include/config/ARCH_WANTS_MODULES_DATA_IN_VMALLOC) \
    $(wildcard include/config/GENERIC_BUG) \
    $(wildcard include/config/KALLSYMS) \
    $(wildcard include/config/SMP) \
    $(wildcard include/config/TRACEPOINTS) \
    $(wildcard include/config/TREE_SRCU) \
    $(wildcard include/config/BPF_EVENTS) \
    $(wildcard include/config/DEBUG_INFO_BTF_MODULES) \
    $(wildcard include/config/JUMP_LABEL) \
    $(wildcard include/config/TRACING) \
    $(wildcard include/config/EVENT_TRACING) \
    $(wildcard include/config/FTRACE_MCOUNT_RECORD) \
    $(wildcard include/config/KPROBES) \
    $(wildcard include/config/HAVE_STATIC_CALL_INLINE) \
    $(wildcard include/config/KUNIT) \
    $(wildcard include/config/PRINTK_INDEX) \
    $(wildcard include/config/MODULE_UNLOAD) \
    $(wildcard include/config/MITIGATION_ITS) \
    $(wildcard include/config/CONSTRUCTORS) \
    $(wildcard include/config/FUNCTION_ERROR_INJECTION) \
    $(wildcard include/config/RETPOLINE) \
    $(wildcard include/config/MODULE_SIG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/list.h \
    $(wildcard include/config/DEBUG_LIST) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/container_of.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/build_bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler.h \
    $(wildcard include/config/TRACE_BRANCH_PROFILING) \
    $(wildcard include/config/PROFILE_ALL_BRANCHES) \
    $(wildcard include/config/OBJTOOL) \
    $(wildcard include/config/64BIT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/rwonce.h \
    $(wildcard include/config/LTO) \
    $(wildcard include/config/AS_HAS_LDAPR) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/rwonce.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-checks.h \
    $(wildcard include/config/KASAN_GENERIC) \
    $(wildcard include/config/KASAN_SW_TAGS) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/bitsperlong.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/posix_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stddef.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/stddef.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/posix_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/posix_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kcsan-checks.h \
    $(wildcard include/config/KCSAN) \
    $(wildcard include/config/KCSAN_WEAK_MEMORY) \
    $(wildcard include/config/KCSAN_IGNORE_ATOMICS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/err.h \
  arch/arm64/include/generated/uapi/asm/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno-base.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/poison.h \
    $(wildcard include/config/ILLEGAL_POINTER_VALUE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/barrier.h \
    $(wildcard include/config/ARM64_PSEUDO_NMI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/barrier.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stat.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/stat.h \
    $(wildcard include/config/COMPAT) \
  arch/arm64/include/generated/uapi/asm/stat.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/stat.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time.h \
    $(wildcard include/config/POSIX_TIMERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cache.h \
    $(wildcard include/config/ARCH_HAS_CACHE_LINE_SIZE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/kernel.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sysinfo.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cache.h \
    $(wildcard include/config/KASAN_HW_TAGS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitops.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/typecheck.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/generic-non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/bitops.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/builtin-__ffs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/builtin-ffs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/builtin-__fls.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/builtin-fls.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/ffz.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/fls64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/sched.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/hweight.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/arch_hweight.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/const_hweight.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cmpxchg.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/lse.h \
    $(wildcard include/config/ARM64_LSE_ATOMICS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/atomic_ll_sc.h \
    $(wildcard include/config/CC_HAS_K_CONSTRAINT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stringify.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/export.h \
    $(wildcard include/config/MODVERSIONS) \
    $(wildcard include/config/HAVE_ARCH_PREL32_RELOCATIONS) \
    $(wildcard include/config/TRIM_UNUSED_KSYMS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative-macros.h \
  arch/arm64/include/generated/asm/cpucaps.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/insn-def.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/brk-imm.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/init.h \
    $(wildcard include/config/STRICT_KERNEL_RWX) \
    $(wildcard include/config/STRICT_MODULE_RWX) \
    $(wildcard include/config/LTO_CLANG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/atomic_lse.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/atomic/atomic-arch-fallback.h \
    $(wildcard include/config/GENERIC_ATOMIC64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/atomic/atomic-long.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/atomic/atomic-instrumented.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instrumented.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kmsan-checks.h \
    $(wildcard include/config/KMSAN) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/instrumented-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/instrumented-lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/non-instrumented-non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/le.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/byteorder.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/byteorder/little_endian.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/byteorder/little_endian.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/swab.h \
  arch/arm64/include/generated/uapi/asm/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/byteorder/generic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/ext2-atomic-setbit.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-enabled.h \
    $(wildcard include/config/KASAN) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/static_key.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/jump_label.h \
    $(wildcard include/config/HAVE_ARCH_JUMP_LABEL_RELATIVE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/jump_label.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/insn.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cputype.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/sysreg.h \
    $(wildcard include/config/BROKEN_GAS_INST) \
    $(wildcard include/config/ARM64_PA_BITS_52) \
    $(wildcard include/config/ARM64_4K_PAGES) \
    $(wildcard include/config/ARM64_16K_PAGES) \
    $(wildcard include/config/ARM64_64K_PAGES) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-tags.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/gpr-num.h \
  arch/arm64/include/generated/asm/sysreg-defs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitfield.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/mte-def.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/math64.h \
    $(wildcard include/config/ARCH_SUPPORTS_INT128) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/math.h \
  arch/arm64/include/generated/asm/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/math64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/time.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/time_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time32.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/param.h \
    $(wildcard include/config/HZ) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/arch_timer.h \
    $(wildcard include/config/ARM_ARCH_TIMER_OOL_WORKAROUND) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/hwcap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/hwcap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cpufeature.h \
    $(wildcard include/config/ARM64_PAN) \
    $(wildcard include/config/ARM64_SW_TTBR0_PAN) \
    $(wildcard include/config/ARM64_SVE) \
    $(wildcard include/config/ARM64_SME) \
    $(wildcard include/config/ARM64_CNP) \
    $(wildcard include/config/ARM64_PTR_AUTH) \
    $(wildcard include/config/ARM64_MTE) \
    $(wildcard include/config/ARM64_DEBUG_PRIORITY_MASKING) \
    $(wildcard include/config/ARM64_BTI) \
    $(wildcard include/config/ARM64_TLB_RANGE) \
    $(wildcard include/config/ARM64_PA_BITS) \
    $(wildcard include/config/ARM64_HW_AFDBM) \
    $(wildcard include/config/ARM64_AMU_EXTN) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bug.h \
    $(wildcard include/config/BUG_ON_DATA_CORRUPTION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-bug.h \
    $(wildcard include/config/DEBUG_BUGVERBOSE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bug.h \
    $(wildcard include/config/BUG) \
    $(wildcard include/config/GENERIC_BUG_RELATIVE_POINTERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instrumentation.h \
    $(wildcard include/config/NOINSTR_VALIDATION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/once_lite.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/panic.h \
    $(wildcard include/config/PANIC_TIMEOUT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/printk.h \
    $(wildcard include/config/MESSAGE_LOGLEVEL_DEFAULT) \
    $(wildcard include/config/CONSOLE_LOGLEVEL_DEFAULT) \
    $(wildcard include/config/CONSOLE_LOGLEVEL_QUIET) \
    $(wildcard include/config/EARLY_PRINTK) \
    $(wildcard include/config/PRINTK) \
    $(wildcard include/config/DYNAMIC_DEBUG) \
    $(wildcard include/config/DYNAMIC_DEBUG_CORE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stdarg.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kern_levels.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/linkage.h \
    $(wildcard include/config/ARCH_USE_SYM_ANNOTATIONS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/linkage.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ratelimit_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock_types_raw.h \
    $(wildcard include/config/DEBUG_SPINLOCK) \
    $(wildcard include/config/DEBUG_LOCK_ALLOC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/spinlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qspinlock_types.h \
    $(wildcard include/config/NR_CPUS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qrwlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/lockdep_types.h \
    $(wildcard include/config/PROVE_RAW_LOCK_NESTING) \
    $(wildcard include/config/LOCKDEP) \
    $(wildcard include/config/LOCK_STAT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kernel.h \
    $(wildcard include/config/PREEMPT_VOLUNTARY_BUILD) \
    $(wildcard include/config/PREEMPT_DYNAMIC) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_CALL) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_KEY) \
    $(wildcard include/config/PREEMPT_) \
    $(wildcard include/config/DEBUG_ATOMIC_SLEEP) \
    $(wildcard include/config/MMU) \
    $(wildcard include/config/PROVE_LOCKING) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/align.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/array_size.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kstrtox.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/log2.h \
    $(wildcard include/config/ARCH_HAS_ILOG2_U32) \
    $(wildcard include/config/ARCH_HAS_ILOG2_U64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/minmax.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/static_call_types.h \
    $(wildcard include/config/HAVE_STATIC_CALL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instruction_pointer.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/smp.h \
    $(wildcard include/config/UP_LATE_INIT) \
    $(wildcard include/config/DEBUG_PREEMPT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cpumask.h \
    $(wildcard include/config/FORCE_NR_CPUS) \
    $(wildcard include/config/HOTPLUG_CPU) \
    $(wildcard include/config/DEBUG_PER_CPU_MAPS) \
    $(wildcard include/config/CPUMASK_OFFSTACK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/threads.h \
    $(wildcard include/config/BASE_SMALL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitmap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/find.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/string.h \
    $(wildcard include/config/BINARY_PRINTF) \
    $(wildcard include/config/FORTIFY_SOURCE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/overflow.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/string.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/string.h \
    $(wildcard include/config/ARCH_HAS_UACCESS_FLUSHCACHE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fortify-string.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/gfp_types.h \
    $(wildcard include/config/CMA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/numa.h \
    $(wildcard include/config/NODES_SHIFT) \
    $(wildcard include/config/NUMA_KEEP_MEMINFO) \
    $(wildcard include/config/NUMA) \
    $(wildcard include/config/HAVE_ARCH_NODE_DEV_GROUP) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/smp_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/llist.h \
    $(wildcard include/config/ARCH_HAVE_NMI_SAFE_CMPXCHG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/preempt.h \
    $(wildcard include/config/PREEMPT_RT) \
    $(wildcard include/config/PREEMPT_COUNT) \
    $(wildcard include/config/TRACE_PREEMPT_TOGGLE) \
    $(wildcard include/config/PREEMPTION) \
    $(wildcard include/config/PREEMPT_NOTIFIERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cleanup.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/preempt.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/thread_info.h \
    $(wildcard include/config/THREAD_INFO_IN_TASK) \
    $(wildcard include/config/GENERIC_ENTRY) \
    $(wildcard include/config/HAVE_ARCH_WITHIN_STACK_FRAMES) \
    $(wildcard include/config/HARDENED_USERCOPY) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/restart_block.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/current.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/thread_info.h \
    $(wildcard include/config/SHADOW_CALL_STACK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/memory.h \
    $(wildcard include/config/ARM64_VA_BITS) \
    $(wildcard include/config/KASAN_SHADOW_OFFSET) \
    $(wildcard include/config/VMAP_STACK) \
    $(wildcard include/config/DEBUG_VIRTUAL) \
    $(wildcard include/config/ZONE_DMA) \
    $(wildcard include/config/ZONE_DMA32) \
    $(wildcard include/config/EFI) \
    $(wildcard include/config/ARM_GIC_V3_ITS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sizes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/page-def.h \
    $(wildcard include/config/ARM64_PAGE_SHIFT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mmdebug.h \
    $(wildcard include/config/DEBUG_VM) \
    $(wildcard include/config/DEBUG_VM_IRQSOFF) \
    $(wildcard include/config/DEBUG_VM_PGFLAGS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/memory_model.h \
    $(wildcard include/config/FLATMEM) \
    $(wildcard include/config/SPARSEMEM_VMEMMAP) \
    $(wildcard include/config/SPARSEMEM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pfn.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/stack_pointer.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/smp.h \
    $(wildcard include/config/ARM64_ACPI_PARKING_PROTOCOL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/percpu.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/percpu.h \
    $(wildcard include/config/HAVE_SETUP_PER_CPU_AREA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu-defs.h \
    $(wildcard include/config/DEBUG_FORCE_WEAK_PER_CPU) \
    $(wildcard include/config/AMD_MEM_ENCRYPT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/clocksource/arm_arch_timer.h \
    $(wildcard include/config/ARM_ARCH_TIMER) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timecounter.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time32.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/compat.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/compat.h \
    $(wildcard include/config/COMPAT_FOR_U64_ALIGNMENT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched.h \
    $(wildcard include/config/VIRT_CPU_ACCOUNTING_NATIVE) \
    $(wildcard include/config/SCHED_INFO) \
    $(wildcard include/config/SCHEDSTATS) \
    $(wildcard include/config/SCHED_CORE) \
    $(wildcard include/config/FAIR_GROUP_SCHED) \
    $(wildcard include/config/RT_GROUP_SCHED) \
    $(wildcard include/config/RT_MUTEXES) \
    $(wildcard include/config/UCLAMP_TASK) \
    $(wildcard include/config/UCLAMP_BUCKETS_COUNT) \
    $(wildcard include/config/KMAP_LOCAL) \
    $(wildcard include/config/CGROUP_SCHED) \
    $(wildcard include/config/BLK_DEV_IO_TRACE) \
    $(wildcard include/config/PREEMPT_RCU) \
    $(wildcard include/config/TASKS_RCU) \
    $(wildcard include/config/TASKS_TRACE_RCU) \
    $(wildcard include/config/PSI) \
    $(wildcard include/config/MEMCG) \
    $(wildcard include/config/LRU_GEN) \
    $(wildcard include/config/COMPAT_BRK) \
    $(wildcard include/config/CGROUPS) \
    $(wildcard include/config/BLK_CGROUP) \
    $(wildcard include/config/PAGE_OWNER) \
    $(wildcard include/config/EVENTFD) \
    $(wildcard include/config/IOMMU_SVA) \
    $(wildcard include/config/CPU_SUP_INTEL) \
    $(wildcard include/config/TASK_DELAY_ACCT) \
    $(wildcard include/config/STACKPROTECTOR) \
    $(wildcard include/config/ARCH_HAS_SCALED_CPUTIME) \
    $(wildcard include/config/CPU_FREQ_TIMES) \
    $(wildcard include/config/VIRT_CPU_ACCOUNTING_GEN) \
    $(wildcard include/config/NO_HZ_FULL) \
    $(wildcard include/config/POSIX_CPUTIMERS) \
    $(wildcard include/config/POSIX_CPU_TIMERS_TASK_WORK) \
    $(wildcard include/config/KEYS) \
    $(wildcard include/config/SYSVIPC) \
    $(wildcard include/config/DETECT_HUNG_TASK) \
    $(wildcard include/config/IO_URING) \
    $(wildcard include/config/AUDIT) \
    $(wildcard include/config/AUDITSYSCALL) \
    $(wildcard include/config/DEBUG_MUTEXES) \
    $(wildcard include/config/TRACE_IRQFLAGS) \
    $(wildcard include/config/UBSAN) \
    $(wildcard include/config/UBSAN_TRAP) \
    $(wildcard include/config/COMPACTION) \
    $(wildcard include/config/TASK_XACCT) \
    $(wildcard include/config/CPUSETS) \
    $(wildcard include/config/X86_CPU_RESCTRL) \
    $(wildcard include/config/FUTEX) \
    $(wildcard include/config/PERF_EVENTS) \
    $(wildcard include/config/NUMA_BALANCING) \
    $(wildcard include/config/RSEQ) \
    $(wildcard include/config/FAULT_INJECTION) \
    $(wildcard include/config/LATENCYTOP) \
    $(wildcard include/config/FUNCTION_GRAPH_TRACER) \
    $(wildcard include/config/KCOV) \
    $(wildcard include/config/UPROBES) \
    $(wildcard include/config/BCACHE) \
    $(wildcard include/config/SECURITY) \
    $(wildcard include/config/BPF_SYSCALL) \
    $(wildcard include/config/GCC_PLUGIN_STACKLEAK) \
    $(wildcard include/config/X86_MCE) \
    $(wildcard include/config/KRETPROBES) \
    $(wildcard include/config/RETHOOK) \
    $(wildcard include/config/ARCH_HAS_PARANOID_L1D_FLUSH) \
    $(wildcard include/config/RV) \
    $(wildcard include/config/ARCH_TASK_STRUCT_ON_STACK) \
    $(wildcard include/config/PREEMPT_NONE) \
    $(wildcard include/config/PREEMPT_VOLUNTARY) \
    $(wildcard include/config/PREEMPT) \
    $(wildcard include/config/MEMBARRIER) \
    $(wildcard include/config/DEBUG_RSEQ) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sched.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pid.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rculist.h \
    $(wildcard include/config/PROVE_RCU_LIST) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcupdate.h \
    $(wildcard include/config/TINY_RCU) \
    $(wildcard include/config/RCU_STRICT_GRACE_PERIOD) \
    $(wildcard include/config/RCU_LAZY) \
    $(wildcard include/config/TASKS_RCU_GENERIC) \
    $(wildcard include/config/RCU_STALL_COMMON) \
    $(wildcard include/config/KVM_XFER_TO_GUEST_WORK) \
    $(wildcard include/config/RCU_NOCB_CPU) \
    $(wildcard include/config/TASKS_RUDE_RCU) \
    $(wildcard include/config/TREE_RCU) \
    $(wildcard include/config/DEBUG_OBJECTS_RCU_HEAD) \
    $(wildcard include/config/PROVE_RCU) \
    $(wildcard include/config/ARCH_WEAK_RELEASE_ACQUIRE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/irqflags.h \
    $(wildcard include/config/IRQSOFF_TRACER) \
    $(wildcard include/config/PREEMPT_TRACER) \
    $(wildcard include/config/DEBUG_IRQFLAGS) \
    $(wildcard include/config/TRACE_IRQFLAGS_SUPPORT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/irqflags.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/ptrace.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/ptrace.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/sve_context.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bottom_half.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/lockdep.h \
    $(wildcard include/config/DEBUG_LOCKING_API_SELFTESTS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/processor.h \
    $(wildcard include/config/KUSER_HELPERS) \
    $(wildcard include/config/ARM64_FORCE_52BIT) \
    $(wildcard include/config/HAVE_HW_BREAKPOINT) \
    $(wildcard include/config/ARM64_PTR_AUTH_KERNEL) \
    $(wildcard include/config/ARM64_TAGGED_ADDR_ABI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/android_vendor.h \
    $(wildcard include/config/ANDROID_VENDOR_OEM_DATA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/android_kabi.h \
    $(wildcard include/config/ANDROID_KABI_RESERVE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/processor.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/vdso/processor.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/hw_breakpoint.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/virt.h \
    $(wildcard include/config/KVM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/sections.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/sections.h \
    $(wildcard include/config/HAVE_FUNCTION_DESCRIPTORS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/kasan.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/mte-kasan.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pgtable-types.h \
    $(wildcard include/config/PGTABLE_LEVELS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/pgtable-nopud.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/pgtable-nop4d.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pgtable-hwdef.h \
    $(wildcard include/config/ARM64_CONT_PTE_SHIFT) \
    $(wildcard include/config/ARM64_CONT_PMD_SHIFT) \
    $(wildcard include/config/ARM64_VA_BITS_52) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pointer_auth.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/prctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/random.h \
    $(wildcard include/config/VMGENID) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/once.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/random.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/ioctl.h \
  arch/arm64/include/generated/uapi/asm/ioctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/ioctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/ioctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/irqnr.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/irqnr.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/prandom.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu.h \
    $(wildcard include/config/NEED_PER_CPU_EMBED_FIRST_CHUNK) \
    $(wildcard include/config/NEED_PER_CPU_PAGE_FIRST_CHUNK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/archrandom.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/arm-smccc.h \
    $(wildcard include/config/ARM64) \
    $(wildcard include/config/HAVE_ARM_SMCCC) \
    $(wildcard include/config/ARM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/spectre.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/fpsimd.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/sigcontext.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/context_tracking_irq.h \
    $(wildcard include/config/CONTEXT_TRACKING_IDLE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcutree.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/wait.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock.h \
  arch/arm64/include/generated/asm/mmiowb.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/mmiowb.h \
    $(wildcard include/config/MMIOWB) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rwlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/spinlock.h \
  arch/arm64/include/generated/asm/qspinlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qspinlock.h \
  arch/arm64/include/generated/asm/qrwlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qrwlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rwlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock_api_smp.h \
    $(wildcard include/config/INLINE_SPIN_LOCK) \
    $(wildcard include/config/INLINE_SPIN_LOCK_BH) \
    $(wildcard include/config/INLINE_SPIN_LOCK_IRQ) \
    $(wildcard include/config/INLINE_SPIN_LOCK_IRQSAVE) \
    $(wildcard include/config/INLINE_SPIN_TRYLOCK) \
    $(wildcard include/config/INLINE_SPIN_TRYLOCK_BH) \
    $(wildcard include/config/UNINLINE_SPIN_UNLOCK) \
    $(wildcard include/config/INLINE_SPIN_UNLOCK_BH) \
    $(wildcard include/config/INLINE_SPIN_UNLOCK_IRQ) \
    $(wildcard include/config/INLINE_SPIN_UNLOCK_IRQRESTORE) \
    $(wildcard include/config/GENERIC_LOCKBREAK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rwlock_api_smp.h \
    $(wildcard include/config/INLINE_READ_LOCK) \
    $(wildcard include/config/INLINE_WRITE_LOCK) \
    $(wildcard include/config/INLINE_READ_LOCK_BH) \
    $(wildcard include/config/INLINE_WRITE_LOCK_BH) \
    $(wildcard include/config/INLINE_READ_LOCK_IRQ) \
    $(wildcard include/config/INLINE_WRITE_LOCK_IRQ) \
    $(wildcard include/config/INLINE_READ_LOCK_IRQSAVE) \
    $(wildcard include/config/INLINE_WRITE_LOCK_IRQSAVE) \
    $(wildcard include/config/INLINE_READ_TRYLOCK) \
    $(wildcard include/config/INLINE_WRITE_TRYLOCK) \
    $(wildcard include/config/INLINE_READ_UNLOCK) \
    $(wildcard include/config/INLINE_WRITE_UNLOCK) \
    $(wildcard include/config/INLINE_READ_UNLOCK_BH) \
    $(wildcard include/config/INLINE_WRITE_UNLOCK_BH) \
    $(wildcard include/config/INLINE_READ_UNLOCK_IRQ) \
    $(wildcard include/config/INLINE_WRITE_UNLOCK_IRQ) \
    $(wildcard include/config/INLINE_READ_UNLOCK_IRQRESTORE) \
    $(wildcard include/config/INLINE_WRITE_UNLOCK_IRQRESTORE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/wait.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/refcount.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sem.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sem.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ipc.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/uidgid.h \
    $(wildcard include/config/MULTIUSER) \
    $(wildcard include/config/USER_NS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/highuid.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rhashtable-types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mutex.h \
    $(wildcard include/config/MUTEX_SPIN_ON_OWNER) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/osq_lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/debug_locks.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/workqueue.h \
    $(wildcard include/config/DEBUG_OBJECTS_WORK) \
    $(wildcard include/config/FREEZER) \
    $(wildcard include/config/WQ_WATCHDOG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timer.h \
    $(wildcard include/config/DEBUG_OBJECTS_TIMERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ktime.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/jiffies.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/jiffies.h \
  include/generated/timeconst.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/ktime.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timekeeping.h \
    $(wildcard include/config/GENERIC_CMOS_UPDATE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/clocksource_ids.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/debugobjects.h \
    $(wildcard include/config/DEBUG_OBJECTS) \
    $(wildcard include/config/DEBUG_OBJECTS_FREE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/ipc.h \
  arch/arm64/include/generated/uapi/asm/ipcbuf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/ipcbuf.h \
  arch/arm64/include/generated/uapi/asm/sembuf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/sembuf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/shm.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/page.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/personality.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/personality.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/getorder.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/shm.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/hugetlb_encode.h \
  arch/arm64/include/generated/uapi/asm/shmbuf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/shmbuf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/shmparam.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/shmparam.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kmsan_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/plist.h \
    $(wildcard include/config/DEBUG_PLIST) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/hrtimer.h \
    $(wildcard include/config/HIGH_RES_TIMERS) \
    $(wildcard include/config/TIME_LOW_RES) \
    $(wildcard include/config/TIMERFD) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/hrtimer_defs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rbtree.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rbtree_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/seqlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timerqueue.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/seccomp.h \
    $(wildcard include/config/SECCOMP) \
    $(wildcard include/config/HAVE_ARCH_SECCOMP_FILTER) \
    $(wildcard include/config/SECCOMP_FILTER) \
    $(wildcard include/config/CHECKPOINT_RESTORE) \
    $(wildcard include/config/SECCOMP_CACHE_DEBUG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/seccomp.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/seccomp.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/unistd.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/unistd.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/unistd.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/seccomp.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/unistd.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/nodemask.h \
    $(wildcard include/config/HIGHMEM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/resource.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/resource.h \
  arch/arm64/include/generated/uapi/asm/resource.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/resource.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/resource.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/latencytop.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/prio.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/signal_types.h \
    $(wildcard include/config/OLD_SIGACTION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/signal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/signal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/signal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/signal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/signal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/signal-defs.h \
  arch/arm64/include/generated/uapi/asm/siginfo.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/siginfo.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/syscall_user_dispatch.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mm_types_task.h \
    $(wildcard include/config/ARCH_WANT_BATCHED_UNMAP_TLB_FLUSH) \
    $(wildcard include/config/SPLIT_PTLOCK_CPUS) \
    $(wildcard include/config/ARCH_ENABLE_SPLIT_PMD_PTLOCK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/task_io_accounting.h \
    $(wildcard include/config/TASK_IO_ACCOUNTING) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/posix-timers.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/alarmtimer.h \
    $(wildcard include/config/RTC_CLASS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/rseq.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kcsan.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rv.h \
    $(wildcard include/config/RV_REACTORS) \
  arch/arm64/include/generated/asm/kmap_size.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/kmap_size.h \
    $(wildcard include/config/DEBUG_KMAP_LOCAL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/task_stack.h \
    $(wildcard include/config/STACK_GROWSUP) \
    $(wildcard include/config/DEBUG_STACK_USAGE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/magic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan.h \
    $(wildcard include/config/KASAN_STACK) \
    $(wildcard include/config/KASAN_VMALLOC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/stat.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/buildid.h \
    $(wildcard include/config/CRASH_CORE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mm_types.h \
    $(wildcard include/config/HAVE_ALIGNED_STRUCT_PAGE) \
    $(wildcard include/config/USERFAULTFD) \
    $(wildcard include/config/PER_VMA_LOCK) \
    $(wildcard include/config/SWAP) \
    $(wildcard include/config/HAVE_ARCH_COMPAT_MMAP_BASES) \
    $(wildcard include/config/AIO) \
    $(wildcard include/config/MMU_NOTIFIER) \
    $(wildcard include/config/TRANSPARENT_HUGEPAGE) \
    $(wildcard include/config/HUGETLB_PAGE) \
    $(wildcard include/config/KSM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/auxvec.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/auxvec.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/auxvec.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kref.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/maple_tree.h \
    $(wildcard include/config/MAPLE_RCU_DISABLED) \
    $(wildcard include/config/DEBUG_MAPLE_TREE_VERBOSE) \
    $(wildcard include/config/DEBUG_MAPLE_TREE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rwsem.h \
    $(wildcard include/config/RWSEM_SPIN_ON_OWNER) \
    $(wildcard include/config/DEBUG_RWSEMS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/completion.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/swait.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/uprobes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/uprobes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/debug-monitors.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/esr.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/probes.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page-flags-layout.h \
  include/generated/bounds.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/sparsemem.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/mmu.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kmod.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/umh.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/gfp.h \
    $(wildcard include/config/ZONE_DEVICE) \
    $(wildcard include/config/PM_SLEEP) \
    $(wildcard include/config/CONTIG_ALLOC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mmzone.h \
    $(wildcard include/config/ARCH_FORCE_MAX_ORDER) \
    $(wildcard include/config/PAGE_BLOCK_ORDER) \
    $(wildcard include/config/MEMORY_ISOLATION) \
    $(wildcard include/config/LRU_GEN_STATS) \
    $(wildcard include/config/MEMORY_HOTPLUG) \
    $(wildcard include/config/PAGE_EXTENSION) \
    $(wildcard include/config/DEFERRED_STRUCT_PAGE_INIT) \
    $(wildcard include/config/HAVE_MEMORYLESS_NODES) \
    $(wildcard include/config/SPARSEMEM_EXTREME) \
    $(wildcard include/config/HAVE_ARCH_PFN_VALID) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/list_nulls.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pageblock-flags.h \
    $(wildcard include/config/HUGETLB_PAGE_SIZE_VARIABLE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page-flags.h \
    $(wildcard include/config/ARCH_USES_PG_UNCACHED) \
    $(wildcard include/config/MEMORY_FAILURE) \
    $(wildcard include/config/PAGE_IDLE_FLAG) \
    $(wildcard include/config/HUGETLB_PAGE_OPTIMIZE_VMEMMAP) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/local_lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/local_lock_internal.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/memory_hotplug.h \
    $(wildcard include/config/HAVE_ARCH_NODEDATA_EXTENSION) \
    $(wildcard include/config/ARCH_HAS_ADD_PAGES) \
    $(wildcard include/config/MEMORY_HOTREMOVE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/notifier.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/srcu.h \
    $(wildcard include/config/TINY_SRCU) \
    $(wildcard include/config/SRCU) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcu_segcblist.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/srcutree.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcu_node_tree.h \
    $(wildcard include/config/RCU_FANOUT) \
    $(wildcard include/config/RCU_FANOUT_LEAF) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/topology.h \
    $(wildcard include/config/USE_PERCPU_NUMA_NODE_ID) \
    $(wildcard include/config/SCHED_SMT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/arch_topology.h \
    $(wildcard include/config/ACPI_CPPC_LIB) \
    $(wildcard include/config/GENERIC_ARCH_TOPOLOGY) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/topology.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/topology.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sysctl.h \
    $(wildcard include/config/SYSCTL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sysctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/elf.h \
    $(wildcard include/config/ARCH_USE_GNU_PROPERTY) \
    $(wildcard include/config/ARCH_HAVE_ELF_PROT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/elf.h \
    $(wildcard include/config/COMPAT_VDSO) \
  arch/arm64/include/generated/asm/user.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/user.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/elf.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/elf-em.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fs.h \
    $(wildcard include/config/READ_ONLY_THP_FOR_FS) \
    $(wildcard include/config/FS_POSIX_ACL) \
    $(wildcard include/config/CGROUP_WRITEBACK) \
    $(wildcard include/config/IMA) \
    $(wildcard include/config/FILE_LOCKING) \
    $(wildcard include/config/FSNOTIFY) \
    $(wildcard include/config/FS_ENCRYPTION) \
    $(wildcard include/config/FS_VERITY) \
    $(wildcard include/config/EPOLL) \
    $(wildcard include/config/UNICODE) \
    $(wildcard include/config/QUOTA) \
    $(wildcard include/config/FS_DAX) \
    $(wildcard include/config/BLOCK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/wait_bit.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kdev_t.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/kdev_t.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/dcache.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rculist_bl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/list_bl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bit_spinlock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/lockref.h \
    $(wildcard include/config/ARCH_USE_CMPXCHG_LOCKREF) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stringhash.h \
    $(wildcard include/config/DCACHE_WORD_ACCESS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/hash.h \
    $(wildcard include/config/HAVE_ARCH_HASH) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/path.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/list_lru.h \
    $(wildcard include/config/MEMCG_KMEM) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/shrinker.h \
    $(wildcard include/config/SHRINKER_DEBUG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/xarray.h \
    $(wildcard include/config/XARRAY_MULTI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/mm.h \
    $(wildcard include/config/ARCH_HAS_MEMBARRIER_CALLBACKS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sync_core.h \
    $(wildcard include/config/ARCH_HAS_SYNC_CORE_BEFORE_USERMODE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ioasid.h \
    $(wildcard include/config/IOASID) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/radix-tree.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/capability.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/capability.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/semaphore.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fcntl.h \
    $(wildcard include/config/ARCH_32BIT_OFF_T) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/fcntl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/fcntl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/fcntl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/openat2.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/migrate_mode.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu-rwsem.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcuwait.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/signal.h \
    $(wildcard include/config/SCHED_AUTOGROUP) \
    $(wildcard include/config/BSD_PROCESS_ACCT) \
    $(wildcard include/config/TASKSTATS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/signal.h \
    $(wildcard include/config/DYNAMIC_SIGFRAME) \
    $(wildcard include/config/PROC_FS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/jobctl.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/task.h \
    $(wildcard include/config/HAVE_EXIT_THREAD) \
    $(wildcard include/config/ARCH_WANTS_DYNAMIC_TASK_STRUCT) \
    $(wildcard include/config/HAVE_ARCH_THREAD_STRUCT_WHITELIST) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/uaccess.h \
    $(wildcard include/config/ARCH_HAS_SUBPAGE_FAULTS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fault-inject-usercopy.h \
    $(wildcard include/config/FAULT_INJECTION_USERCOPY) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/uaccess.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/kernel-pgtable.h \
    $(wildcard include/config/RANDOMIZE_BASE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/boot.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-extable.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/mte.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/extable.h \
    $(wildcard include/config/BPF_JIT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/access_ok.h \
    $(wildcard include/config/ALTERNATE_USER_ADDRESS_SPACE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cred.h \
    $(wildcard include/config/DEBUG_CREDENTIALS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/key.h \
    $(wildcard include/config/KEY_NOTIFICATIONS) \
    $(wildcard include/config/NET) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/assoc_array.h \
    $(wildcard include/config/ASSOCIATIVE_ARRAY) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/user.h \
    $(wildcard include/config/VFIO_PCI_ZDEV_KVM) \
    $(wildcard include/config/WATCH_QUEUE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu_counter.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ratelimit.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rcu_sync.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/delayed_call.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/uuid.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/uuid.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/errseq.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ioprio.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/rt.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/iocontext.h \
    $(wildcard include/config/BLK_ICQ) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/ioprio.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fs_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mount.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mnt_idmapping.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/slab.h \
    $(wildcard include/config/DEBUG_SLAB) \
    $(wildcard include/config/FAILSLAB) \
    $(wildcard include/config/KFENCE) \
    $(wildcard include/config/SLAB) \
    $(wildcard include/config/SLUB) \
    $(wildcard include/config/SLOB) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu-refcount.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/fs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/quota.h \
    $(wildcard include/config/QUOTA_NETLINK_INTERFACE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/dqblk_xfs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/dqblk_v1.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/dqblk_v2.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/dqblk_qtree.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/projid.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/quota.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/nfs_fs_i.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kobject.h \
    $(wildcard include/config/UEVENT_HELPER) \
    $(wildcard include/config/DEBUG_KOBJECT_RELEASE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sysfs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kernfs.h \
    $(wildcard include/config/KERNFS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/idr.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kobject_ns.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/moduleparam.h \
    $(wildcard include/config/ALPHA) \
    $(wildcard include/config/IA64) \
    $(wildcard include/config/PPC64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rbtree_latch.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/error-injection.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/error-injection.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/tracepoint-defs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/module.h \
    $(wildcard include/config/ARM64_MODULE_PLTS) \
    $(wildcard include/config/DYNAMIC_FTRACE) \
    $(wildcard include/config/HAVE_MOD_ARCH_SPECIFIC) \
    $(wildcard include/config/ARM64_ERRATUM_843419) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/module.h \
    $(wildcard include/config/MODULES_USE_ELF_REL) \
    $(wildcard include/config/MODULES_USE_ELF_RELA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kallsyms.h \
    $(wildcard include/config/KALLSYMS_ALL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mm.h \
    $(wildcard include/config/HAVE_ARCH_MMAP_RND_BITS) \
    $(wildcard include/config/HAVE_ARCH_MMAP_RND_COMPAT_BITS) \
    $(wildcard include/config/MEM_SOFT_DIRTY) \
    $(wildcard include/config/ARCH_USES_HIGH_VMA_FLAGS) \
    $(wildcard include/config/ARCH_HAS_PKEYS) \
    $(wildcard include/config/PPC) \
    $(wildcard include/config/X86) \
    $(wildcard include/config/PARISC) \
    $(wildcard include/config/SPARC64) \
    $(wildcard include/config/HAVE_ARCH_USERFAULTFD_MINOR) \
    $(wildcard include/config/SHMEM) \
    $(wildcard include/config/MIGRATION) \
    $(wildcard include/config/ARCH_HAS_PTE_SPECIAL) \
    $(wildcard include/config/ARCH_HAS_PTE_DEVMAP) \
    $(wildcard include/config/DEBUG_VM_RB) \
    $(wildcard include/config/HAVE_FAST_GUP) \
    $(wildcard include/config/PAGE_POISONING) \
    $(wildcard include/config/INIT_ON_ALLOC_DEFAULT_ON) \
    $(wildcard include/config/INIT_ON_FREE_DEFAULT_ON) \
    $(wildcard include/config/DEBUG_PAGEALLOC) \
    $(wildcard include/config/HUGETLBFS) \
    $(wildcard include/config/MAPPING_DIRTY_HELPERS) \
    $(wildcard include/config/ANON_VMA_NAME) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/mmap_lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/range.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page_ext.h \
    $(wildcard include/config/PAGE_PINNER) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stacktrace.h \
    $(wildcard include/config/ARCH_STACKWALK) \
    $(wildcard include/config/STACKTRACE) \
    $(wildcard include/config/HAVE_RELIABLE_STACKTRACE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stackdepot.h \
    $(wildcard include/config/STACKDEPOT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page_ref.h \
    $(wildcard include/config/DEBUG_PAGE_REF) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pgtable.h \
    $(wildcard include/config/HIGHPTE) \
    $(wildcard include/config/ARCH_HAS_NONLEAF_PMD_YOUNG) \
    $(wildcard include/config/GUP_GET_PTE_LOW_HIGH) \
    $(wildcard include/config/HAVE_ARCH_TRANSPARENT_HUGEPAGE_PUD) \
    $(wildcard include/config/HAVE_ARCH_SOFT_DIRTY) \
    $(wildcard include/config/ARCH_ENABLE_THP_MIGRATION) \
    $(wildcard include/config/HAVE_ARCH_HUGE_VMAP) \
    $(wildcard include/config/X86_ESPFIX64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pgtable.h \
    $(wildcard include/config/PAGE_TABLE_CHECK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/proc-fns.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/pgtable-prot.h \
    $(wildcard include/config/ARM64_BTI_KERNEL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/tlbflush.h \
    $(wildcard include/config/ARM64_WORKAROUND_REPEAT_TLBI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/fixmap.h \
    $(wildcard include/config/ACPI_APEI_GHES) \
    $(wildcard include/config/ARM_SDE_INTERFACE) \
    $(wildcard include/config/UNMAP_KERNEL_AT_EL0) \
    $(wildcard include/config/RELOCATABLE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/fixmap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page_table_check.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/android_erratum_pgtable.h \
    $(wildcard include/config/ANDROID_ARM64_WORKAROUND_DMA_BEYOND_POC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/pgtable_uffd.h \
    $(wildcard include/config/HAVE_ARCH_USERFAULTFD_WP) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/pgsize_migration_inline.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/page_pinner.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/memremap.h \
    $(wildcard include/config/DEVICE_PRIVATE) \
    $(wildcard include/config/PCI_P2PDMA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ioport.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/huge_mm.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/sched/coredump.h \
    $(wildcard include/config/CORE_DUMP_DEFAULT_ELF_HEADERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/vmstat.h \
    $(wildcard include/config/VM_EVENT_COUNTERS) \
    $(wildcard include/config/DEBUG_TLBFLUSH) \
    $(wildcard include/config/PER_VMA_LOCK_STATS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/vm_event_item.h \
    $(wildcard include/config/MEMORY_BALLOON) \
    $(wildcard include/config/BALLOON_COMPACTION) \
    $(wildcard include/config/ZSWAP) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/vmalloc.h \
    $(wildcard include/config/HAVE_ARCH_HUGE_VMALLOC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/vmalloc.h \
    $(wildcard include/config/PTDUMP_DEBUGFS) \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/core.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/ks_dbg.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/access.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/symbol.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.h \

/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o: $(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o)

$(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/discover.o):
