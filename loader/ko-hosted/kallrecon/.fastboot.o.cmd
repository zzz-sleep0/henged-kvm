cmd_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o := clang-18 -Wp,-MMD,/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/.fastboot.o.d -nostdinc -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include -I./arch/arm64/include/generated -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include -I./include -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/arch/arm64/include/uapi -I./arch/arm64/include/generated/uapi -I/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/uapi -I./include/generated/uapi -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler-version.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/kconfig.h -include /root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/include/linux/compiler_types.h -D__KERNEL__ --target=aarch64-linux-gnu -fintegrated-as -Werror=unknown-warning-option -Werror=ignored-optimization-argument -mlittle-endian -DKASAN_SHADOW_SCALE_SHIFT= -Qunused-arguments -fmacro-prefix-map=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166/source/= -Wall -Wundef -Werror=strict-prototypes -Wno-trigraphs -fno-strict-aliasing -fno-common -fshort-wchar -fno-PIE -Werror=implicit-function-declaration -Werror=implicit-int -Werror=return-type -Wno-format-security -std=gnu11 -mgeneral-regs-only -DCONFIG_CC_HAS_K_CONSTRAINT=1 -Wno-psabi -fasynchronous-unwind-tables -mbranch-protection=pac-ret -Wa,-march=armv8.5-a -DARM64_ASM_ARCH='"armv8.5-a"' -ffixed-x18 -DKASAN_SHADOW_SCALE_SHIFT= -fno-delete-null-pointer-checks -Wno-frame-address -Wno-format-truncation -Wno-format-overflow -Wno-address-of-packed-member -O2 -Wframe-larger-than=2048 -fstack-protector-strong -Wno-gnu -Wno-unused-but-set-variable -Wno-unused-const-variable -fno-omit-frame-pointer -fno-optimize-sibling-calls -ftrivial-auto-var-init=zero -fno-stack-clash-protection -fsanitize=kcfi -Wvla -Wno-pointer-sign -Wcast-function-type -Werror -Wimplicit-fallthrough -fno-strict-overflow -fno-stack-check -Werror=date-time -Werror=incompatible-pointer-types -fno-builtin-wcslen -Wno-initializer-overrides -Wno-sign-compare -Wno-pointer-to-enum-cast -Wno-tautological-constant-out-of-range-compare -Wno-unaligned-access -Wno-cast-function-type-strict -Wno-enum-compare-conditional -g -gdwarf-4 -mstack-protector-guard=sysreg -mstack-protector-guard-reg=sp_el0 -mstack-protector-guard-offset=1592 -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/../../abi -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted -I/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes  -fsanitize=array-bounds -fsanitize=local-bounds -fsanitize-undefined-trap-on-error  -DMODULE  -DKBUILD_BASENAME='"fastboot"' -DKBUILD_MODNAME='"hosted_guest"' -D__KBUILD_MODNAME=kmod_hosted_guest -c -o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.c  

source_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o := /root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.c

deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o := \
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

/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o: $(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o)

$(deps_/root/hosted-work/hosted-linux-guest/loader/ko-hosted/kallrecon/fastboot.o):
