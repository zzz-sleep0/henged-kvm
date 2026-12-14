ifndef KP_DIR
KP_DIR := ../KernelPatch
endif
ifndef TARGET_COMPILE
TARGET_COMPILE := aarch64-linux-gnu-
endif

CC := $(TARGET_COMPILE)gcc

INCLUDE_DIRS := . include patch/include linux/include linux/arch/arm64/include linux/tools/arch/arm64/include
INCLUDE_FLAGS := $(foreach dir,$(INCLUDE_DIRS),-I$(KP_DIR)/kernel/$(dir))

CFLAGS := -O2 -Wall -fno-pie -fno-pic -fno-stack-protector -ffreestanding \
          -fno-builtin -fno-asynchronous-unwind-tables -fno-unwind-tables \
          -mgeneral-regs-only -mno-outline-atomics -ffixed-x18

ABI_HDR := $(abspath $(CURDIR)/../../abi/hosted-abi.h)

OBJS := gtest.o ledger.o switch.o vectors.o

all: kpm-gtest.kpm guest.dtb

guest.dtb: ../../config/guest.dts
	dtc -I dts -O dtb -o $@ $<

kpm-gtest.kpm: $(OBJS)
	$(CC) -r -nostdlib -o $@ $^

gtest.o: gtest.c ledger.h $(ABI_HDR)
	$(CC) $(CFLAGS) $(INCLUDE_FLAGS) -Tgtest.lds -c -o $@ $<

ledger.o: ledger.c ledger.h $(ABI_HDR)
	$(CC) $(CFLAGS) $(INCLUDE_FLAGS) -Tgtest.lds -c -o $@ $<

switch.o: switch.S
	$(CC) $(CFLAGS) -c -o $@ $<

vectors.o: vectors.S
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f *.o *.kpm guest.dtb

.PHONY: all clean
