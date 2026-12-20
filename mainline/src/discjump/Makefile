CROSS_COMPILE ?= mipsel-linux-
CC = $(CROSS_COMPILE)gcc
LD = $(CROSS_COMPILE)ld
CFLAGS = -O2 -G 0 -EL -march=mips32r2 -mabi=32 -msoft-float -mno-abicalls -fno-pic -mlong-calls -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-common -mno-check-zero-division -nostdinc -Wall -Wextra -Wno-unused-parameter
ASFLAGS = -G 0 -EL -march=mips32r2 -mabi=32 -msoft-float -mno-abicalls -fno-pic

all: discjump.ko

discjump.ko: discjump.o stub.o
	$(LD) -r -o $@ $^

%.o: %.S
	$(CC) $(ASFLAGS) -c -o $@ $<

clean:
	rm -f *.o *.ko

.PHONY: all clean
