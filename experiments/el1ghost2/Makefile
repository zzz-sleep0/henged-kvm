obj-m += el1ghost2.o
el1ghost2-y := main.o vec.o \
	kr/core.o kr/access.o kr/discover.o kr/symbol.o kr/slide.o \
	kr/fastboot.o kr/hint.o kr/variant.o kr/anchor.o
ccflags-y += -I$(src)/kr -Wno-declaration-after-statement -Wno-unused-variable -Wno-unused-function -Wno-strict-prototypes -std=gnu11
