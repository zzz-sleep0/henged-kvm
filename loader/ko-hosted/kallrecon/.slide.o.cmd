cmd_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o := clang-18 -Wp,-MMD,/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/.slide.o.d -nostdinc -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include -I./arch/arm64/include/generated -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include -I./include -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi -I./arch/arm64/include/generated/uapi -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi -I./include/generated/uapi -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h -D__KERNEL__ --target=aarch64-linux-gnu -fintegrated-as -Werror=unknown-warning-option -Werror=ignored-optimization-argument -mlittle-endian -DKASAN_SHADOW_SCALE_SHIFT= -Qunused-arguments -fmacro-prefix-map=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/= -Wall -Wundef -Werror=strict-prototypes -Wno-trigraphs -fno-strict-aliasing -fno-common -fshort-wchar -fno-PIE -Werror=implicit-function-declaration -Werror=implicit-int -Werror=return-type -Wno-format-security -std=gnu11 -mgeneral-regs-only -DCONFIG_CC_HAS_K_CONSTRAINT=1 -Wno-psabi -fasynchronous-unwind-tables -mbranch-protection=pac-ret -Wa,-march=armv8.5-a -DARM64_ASM_ARCH='"armv8.5-a"' -ffixed-x18 -DKASAN_SHADOW_SCALE_SHIFT= -fno-delete-null-pointer-checks -Wno-frame-address -Wno-format-truncation -Wno-format-overflow -Wno-address-of-packed-member -O2 -Wframe-larger-than=2048 -fstack-protector-strong -Wno-gnu -Wno-unused-but-set-variable -Wno-unused-const-variable -fno-omit-frame-pointer -fno-optimize-sibling-calls -ftrivial-auto-var-init=zero -fno-stack-clash-protection -fsanitize=kcfi -Wvla -Wno-pointer-sign -Wcast-function-type -Werror -Wimplicit-fallthrough -fno-strict-overflow -fno-stack-check -Werror=date-time -Werror=incompatible-pointer-types -fno-builtin-wcslen -Wno-initializer-overrides -Wno-sign-compare -Wno-pointer-to-enum-cast -Wno-tautological-constant-out-of-range-compare -Wno-unaligned-access -Wno-cast-function-type-strict -Wno-enum-compare-conditional -g -gdwarf-4 -mstack-protector-guard=sysreg -mstack-protector-guard-reg=sp_el0 -mstack-protector-guard-offset=1592 -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/../../abi -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes  -fsanitize=array-bounds -fsanitize=local-bounds -fsanitize-undefined-trap-on-error  -DMODULE  -DKBUILD_BASENAME='"slide"' -DKBUILD_MODNAME='"hosted_guest"' -D__KBUILD_MODNAME=kmod_hosted_guest -c -o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.c  

source_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o := /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.c

deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o := \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/types.h \
    $(wildcard include/config/HAVE_UID16) \
    $(wildcard include/config/UID16) \
    $(wildcard include/config/ARCH_DMA_ADDR_T_64BIT) \
    $(wildcard include/config/PHYS_ADDR_T_64BIT) \
    $(wildcard include/config/64BIT) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kernel.h \
    $(wildcard include/config/PREEMPT_VOLUNTARY_BUILD) \
    $(wildcard include/config/PREEMPT_DYNAMIC) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_CALL) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_KEY) \
    $(wildcard include/config/PREEMPT_) \
    $(wildcard include/config/DEBUG_ATOMIC_SLEEP) \
    $(wildcard include/config/SMP) \
    $(wildcard include/config/MMU) \
    $(wildcard include/config/PROVE_LOCKING) \
    $(wildcard include/config/TRACING) \
    $(wildcard include/config/FTRACE_MCOUNT_RECORD) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stdarg.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/align.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/array_size.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler.h \
    $(wildcard include/config/TRACE_BRANCH_PROFILING) \
    $(wildcard include/config/PROFILE_ALL_BRANCHES) \
    $(wildcard include/config/OBJTOOL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/rwonce.h \
    $(wildcard include/config/LTO) \
    $(wildcard include/config/AS_HAS_LDAPR) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/rwonce.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-checks.h \
    $(wildcard include/config/KASAN_GENERIC) \
    $(wildcard include/config/KASAN_SW_TAGS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kcsan-checks.h \
    $(wildcard include/config/KCSAN) \
    $(wildcard include/config/KCSAN_WEAK_MEMORY) \
    $(wildcard include/config/KCSAN_IGNORE_ATOMICS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/linkage.h \
    $(wildcard include/config/ARCH_USE_SYM_ANNOTATIONS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stringify.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/export.h \
    $(wildcard include/config/MODVERSIONS) \
    $(wildcard include/config/HAVE_ARCH_PREL32_RELOCATIONS) \
    $(wildcard include/config/MODULES) \
    $(wildcard include/config/TRIM_UNUSED_KSYMS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/linkage.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/container_of.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/build_bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/err.h \
  arch/arm64/include/generated/uapi/asm/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno-base.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitops.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/typecheck.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/kernel.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sysinfo.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/generic-non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/barrier.h \
    $(wildcard include/config/ARM64_PSEUDO_NMI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/barrier.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kstrtox.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/log2.h \
    $(wildcard include/config/ARCH_HAS_ILOG2_U32) \
    $(wildcard include/config/ARCH_HAS_ILOG2_U64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/math.h \
  arch/arm64/include/generated/asm/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/minmax.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/panic.h \
    $(wildcard include/config/PANIC_TIMEOUT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/printk.h \
    $(wildcard include/config/MESSAGE_LOGLEVEL_DEFAULT) \
    $(wildcard include/config/CONSOLE_LOGLEVEL_DEFAULT) \
    $(wildcard include/config/CONSOLE_LOGLEVEL_QUIET) \
    $(wildcard include/config/EARLY_PRINTK) \
    $(wildcard include/config/PRINTK) \
    $(wildcard include/config/PRINTK_INDEX) \
    $(wildcard include/config/DYNAMIC_DEBUG) \
    $(wildcard include/config/DYNAMIC_DEBUG_CORE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kern_levels.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ratelimit_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/param.h \
    $(wildcard include/config/HZ) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/param.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/once_lite.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/static_call_types.h \
    $(wildcard include/config/HAVE_STATIC_CALL) \
    $(wildcard include/config/HAVE_STATIC_CALL_INLINE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instruction_pointer.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/string.h \
    $(wildcard include/config/BINARY_PRINTF) \
    $(wildcard include/config/FORTIFY_SOURCE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/overflow.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/string.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/string.h \
    $(wildcard include/config/ARCH_HAS_UACCESS_FLUSHCACHE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/fortify-string.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bug.h \
    $(wildcard include/config/GENERIC_BUG) \
    $(wildcard include/config/BUG_ON_DATA_CORRUPTION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-bug.h \
    $(wildcard include/config/DEBUG_BUGVERBOSE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bug.h \
    $(wildcard include/config/BUG) \
    $(wildcard include/config/GENERIC_BUG_RELATIVE_POINTERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instrumentation.h \
    $(wildcard include/config/NOINSTR_VALIDATION) \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/core.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.h \

/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o: $(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o)

$(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/slide.o):
