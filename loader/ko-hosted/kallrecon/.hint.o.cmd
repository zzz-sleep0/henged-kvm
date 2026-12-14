cmd_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o := clang-18 -Wp,-MMD,/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/.hint.o.d -nostdinc -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include -I./arch/arm64/include/generated -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include -I./include -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi -I./arch/arm64/include/generated/uapi -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi -I./include/generated/uapi -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h -D__KERNEL__ --target=aarch64-linux-gnu -fintegrated-as -Werror=unknown-warning-option -Werror=ignored-optimization-argument -mlittle-endian -DKASAN_SHADOW_SCALE_SHIFT= -Qunused-arguments -fmacro-prefix-map=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/= -Wall -Wundef -Werror=strict-prototypes -Wno-trigraphs -fno-strict-aliasing -fno-common -fshort-wchar -fno-PIE -Werror=implicit-function-declaration -Werror=implicit-int -Werror=return-type -Wno-format-security -std=gnu11 -mgeneral-regs-only -DCONFIG_CC_HAS_K_CONSTRAINT=1 -Wno-psabi -fasynchronous-unwind-tables -mbranch-protection=pac-ret -Wa,-march=armv8.5-a -DARM64_ASM_ARCH='"armv8.5-a"' -ffixed-x18 -DKASAN_SHADOW_SCALE_SHIFT= -fno-delete-null-pointer-checks -Wno-frame-address -Wno-format-truncation -Wno-format-overflow -Wno-address-of-packed-member -O2 -Wframe-larger-than=2048 -fstack-protector-strong -Wno-gnu -Wno-unused-but-set-variable -Wno-unused-const-variable -fno-omit-frame-pointer -fno-optimize-sibling-calls -ftrivial-auto-var-init=zero -fno-stack-clash-protection -fsanitize=kcfi -Wvla -Wno-pointer-sign -Wcast-function-type -Werror -Wimplicit-fallthrough -fno-strict-overflow -fno-stack-check -Werror=date-time -Werror=incompatible-pointer-types -fno-builtin-wcslen -Wno-initializer-overrides -Wno-sign-compare -Wno-pointer-to-enum-cast -Wno-tautological-constant-out-of-range-compare -Wno-unaligned-access -Wno-cast-function-type-strict -Wno-enum-compare-conditional -g -gdwarf-4 -mstack-protector-guard=sysreg -mstack-protector-guard-reg=sp_el0 -mstack-protector-guard-offset=1592 -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/../../abi -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes  -fsanitize=array-bounds -fsanitize=local-bounds -fsanitize-undefined-trap-on-error  -DMODULE  -DKBUILD_BASENAME='"hint"' -DKBUILD_MODNAME='"hosted_guest"' -D__KBUILD_MODNAME=kmod_hosted_guest -c -o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.c  

source_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o := /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.c

deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o := \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/atomic.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/atomic.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/barrier.h \
    $(wildcard include/config/ARM64_PSEUDO_NMI) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/barrier.h \
    $(wildcard include/config/SMP) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cmpxchg.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/build_bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/lse.h \
    $(wildcard include/config/ARM64_LSE_ATOMICS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/atomic_ll_sc.h \
    $(wildcard include/config/CC_HAS_K_CONSTRAINT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stringify.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/export.h \
    $(wildcard include/config/MODVERSIONS) \
    $(wildcard include/config/HAVE_ARCH_PREL32_RELOCATIONS) \
    $(wildcard include/config/MODULES) \
    $(wildcard include/config/TRIM_UNUSED_KSYMS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/alternative-macros.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/const.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/bits.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock.h \
    $(wildcard include/config/DEBUG_SPINLOCK) \
    $(wildcard include/config/PREEMPTION) \
    $(wildcard include/config/DEBUG_LOCK_ALLOC) \
    $(wildcard include/config/PREEMPT_RT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/typecheck.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/preempt.h \
    $(wildcard include/config/PREEMPT_COUNT) \
    $(wildcard include/config/DEBUG_PREEMPT) \
    $(wildcard include/config/TRACE_PREEMPT_TOGGLE) \
    $(wildcard include/config/PREEMPT_NOTIFIERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/linkage.h \
    $(wildcard include/config/ARCH_USE_SYM_ANNOTATIONS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/linkage.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cleanup.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/list.h \
    $(wildcard include/config/DEBUG_LIST) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/container_of.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/err.h \
  arch/arm64/include/generated/uapi/asm/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/errno-base.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/poison.h \
    $(wildcard include/config/ILLEGAL_POINTER_VALUE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/preempt.h \
    $(wildcard include/config/PREEMPT_DYNAMIC) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/jump_label.h \
    $(wildcard include/config/JUMP_LABEL) \
    $(wildcard include/config/HAVE_ARCH_JUMP_LABEL_RELATIVE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/jump_label.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/insn.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/thread_info.h \
    $(wildcard include/config/THREAD_INFO_IN_TASK) \
    $(wildcard include/config/GENERIC_ENTRY) \
    $(wildcard include/config/HAVE_ARCH_WITHIN_STACK_FRAMES) \
    $(wildcard include/config/HARDENED_USERCOPY) \
    $(wildcard include/config/BUG) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/limits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bug.h \
    $(wildcard include/config/GENERIC_BUG) \
    $(wildcard include/config/BUG_ON_DATA_CORRUPTION) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/bug.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/asm-bug.h \
    $(wildcard include/config/DEBUG_BUGVERBOSE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bug.h \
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
    $(wildcard include/config/PRINTK_INDEX) \
    $(wildcard include/config/DYNAMIC_DEBUG) \
    $(wildcard include/config/DYNAMIC_DEBUG_CORE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/stdarg.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kern_levels.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/ratelimit_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bits.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/param.h \
    $(wildcard include/config/HZ) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/param.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/spinlock_types_raw.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/spinlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qspinlock_types.h \
    $(wildcard include/config/NR_CPUS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/qrwlock_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/byteorder.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/byteorder/little_endian.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/byteorder/little_endian.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/swab.h \
  arch/arm64/include/generated/uapi/asm/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/asm-generic/swab.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/byteorder/generic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/lockdep_types.h \
    $(wildcard include/config/PROVE_RAW_LOCK_NESTING) \
    $(wildcard include/config/LOCKDEP) \
    $(wildcard include/config/LOCK_STAT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/restart_block.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/math64.h \
    $(wildcard include/config/ARCH_SUPPORTS_INT128) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/math.h \
  arch/arm64/include/generated/asm/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/div64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/kernel.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/sysinfo.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/math64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time64.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/time.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/time_types.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/errno.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/current.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitops.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/instrumented-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/instrumented-lock.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/non-instrumented-non-atomic.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/le.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/bitops/ext2-atomic-setbit.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/thread_info.h \
    $(wildcard include/config/ARM64_SW_TTBR0_PAN) \
    $(wildcard include/config/SHADOW_CALL_STACK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/memory.h \
    $(wildcard include/config/ARM64_VA_BITS) \
    $(wildcard include/config/KASAN_SHADOW_OFFSET) \
    $(wildcard include/config/KASAN) \
    $(wildcard include/config/VMAP_STACK) \
    $(wildcard include/config/ARM64_4K_PAGES) \
    $(wildcard include/config/KASAN_HW_TAGS) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/irqflags.h \
    $(wildcard include/config/PROVE_LOCKING) \
    $(wildcard include/config/TRACE_IRQFLAGS) \
    $(wildcard include/config/IRQSOFF_TRACER) \
    $(wildcard include/config/PREEMPT_TRACER) \
    $(wildcard include/config/DEBUG_IRQFLAGS) \
    $(wildcard include/config/TRACE_IRQFLAGS_SUPPORT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/irqflags.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/ptrace.h \
    $(wildcard include/config/COMPAT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cpufeature.h \
    $(wildcard include/config/ARM64_PAN) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cputype.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/sysreg.h \
    $(wildcard include/config/BROKEN_GAS_INST) \
    $(wildcard include/config/ARM64_PA_BITS_52) \
    $(wildcard include/config/ARM64_16K_PAGES) \
    $(wildcard include/config/ARM64_64K_PAGES) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-tags.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/gpr-num.h \
  arch/arm64/include/generated/asm/sysreg-defs.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bitfield.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/hwcap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/hwcap.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/log2.h \
    $(wildcard include/config/ARCH_HAS_ILOG2_U32) \
    $(wildcard include/config/ARCH_HAS_ILOG2_U64) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kernel.h \
    $(wildcard include/config/PREEMPT_VOLUNTARY_BUILD) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_CALL) \
    $(wildcard include/config/HAVE_PREEMPT_DYNAMIC_KEY) \
    $(wildcard include/config/PREEMPT_) \
    $(wildcard include/config/DEBUG_ATOMIC_SLEEP) \
    $(wildcard include/config/MMU) \
    $(wildcard include/config/TRACING) \
    $(wildcard include/config/FTRACE_MCOUNT_RECORD) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/align.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/array_size.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kstrtox.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/minmax.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/static_call_types.h \
    $(wildcard include/config/HAVE_STATIC_CALL) \
    $(wildcard include/config/HAVE_STATIC_CALL_INLINE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/instruction_pointer.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/ptrace.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi/asm/sve_context.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/percpu.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/percpu.h \
    $(wildcard include/config/HAVE_SETUP_PER_CPU_AREA) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/threads.h \
    $(wildcard include/config/BASE_SMALL) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/percpu-defs.h \
    $(wildcard include/config/DEBUG_FORCE_WEAK_PER_CPU) \
    $(wildcard include/config/AMD_MEM_ENCRYPT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/bottom_half.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/lockdep.h \
    $(wildcard include/config/DEBUG_LOCKING_API_SELFTESTS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/smp.h \
    $(wildcard include/config/UP_LATE_INIT) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cpumask.h \
    $(wildcard include/config/FORCE_NR_CPUS) \
    $(wildcard include/config/HOTPLUG_CPU) \
    $(wildcard include/config/DEBUG_PER_CPU_MAPS) \
    $(wildcard include/config/CPUMASK_OFFSTACK) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/smp.h \
    $(wildcard include/config/ARM64_ACPI_PARKING_PROTOCOL) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/processor.h \
    $(wildcard include/config/KUSER_HELPERS) \
    $(wildcard include/config/ARM64_FORCE_52BIT) \
    $(wildcard include/config/HAVE_HW_BREAKPOINT) \
    $(wildcard include/config/ARM64_PTR_AUTH_KERNEL) \
    $(wildcard include/config/ARM64_TAGGED_ADDR_ABI) \
    $(wildcard include/config/GCC_PLUGIN_STACKLEAK) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/cache.h \
    $(wildcard include/config/ARCH_HAS_CACHE_LINE_SIZE) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/cache.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kasan-enabled.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/static_key.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/mte-def.h \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/rwlock.h \
    $(wildcard include/config/PREEMPT) \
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
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/jiffies.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time.h \
    $(wildcard include/config/POSIX_TIMERS) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/time32.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi/linux/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/asm/arch_timer.h \
    $(wildcard include/config/ARM_ARCH_TIMER_OOL_WORKAROUND) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/clocksource/arm_arch_timer.h \
    $(wildcard include/config/ARM_ARCH_TIMER) \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/timecounter.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/asm-generic/timex.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time32.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/time.h \
  /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/vdso/jiffies.h \
  include/generated/timeconst.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/core.h \
  /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.h \

/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o: $(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o)

$(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/hint.o):
