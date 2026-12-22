CROSS_COMPILE ?= mipsel-linux-
CC = $(CROSS_COMPILE)gcc
LD = $(CROSS_COMPILE)ld
CFLAGS = -O2 -G 0 -EL -march=mips32r2 -mabi=32 -msoft-float -mno-abicalls -fno-pic -mlong-calls -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-common -mno-check-zero-division -nostdinc -Wall -Wextra -Wno-unused-parameter

all: panelcut.ko

panelcut.ko: panelcut.o
	$(LD) -r -o $@ $^

clean:
	rm -f *.o *.ko

.PHONY: all clean
