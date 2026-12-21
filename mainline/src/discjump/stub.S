/*
 * Position-independent stub, copied by discjump.ko to physical 0x1000 (below the stock kernel, never used by it)
 * and entered through KSEG1 with interrupts off. a0 = KSEG1 address of struct ctl (see discjump.c).
 */
#define zero $0
#define v0 $2
#define a0 $4
#define a1 $5
#define a2 $6
#define a3 $7
#define t0 $8
#define t1 $9
#define t2 $10
#define t3 $11
#define t4 $12
#define t5 $13
#define t6 $14
#define s0 $16
#define s1 $17
#define s2 $18
#define s3 $19
#define s4 $20
#define s5 $21
#define s7 $23
#define t9 $25
#define ra $31

	.set	noreorder
	.set	noat
	.set	mips32r2
	.text
	.globl	dj_stub_start, dj_stub_entry, dj_stub_park, dj_stub_end

#define CTL_ENTRY	0
#define CTL_REGS	4
#define CTL_LIST	20
#define CTL_DSIZE	24
#define CTL_DLINE	28
#define CTL_SSIZE	32
#define CTL_SLINE	36
#define CTL_ISIZE	40
#define CTL_ILINE	44
#define CTL_CRUMBS	48
#define CTL_WDT		52
#define CTL_NSEG	56
#define CTL_SEG		60

#define TCU		0xb0002000

dj_stub_start:

/*
 * A CPU parks here (IRQs off): flag 0x7a2c at crumbs+0xfe0+4*cpu, then spin on its mailbox at crumbs+0xff0+4*cpu;
 * when set, jump there with a0 = ctl.
 */
dj_stub_park:
	mfc0	t3, $15, 1
	andi	t3, t3, 0x3ff
	sll	t3, t3, 2
	lui	t0, 0xa000
	addu	t0, t0, t3
	li	t1, 0x7a2c
	sw	t1, 0x7fe0(t0)
1:	li	t2, 4096
2:	bnez	t2, 2b
	addiu	t2, t2, -1
	lw	t1, 0x7ff0(t0)
	beqz	t1, 1b
	lui	a0, 0xa000
	jr	t1
	ori	a0, a0, 0x6000

dj_stub_entry:
	move	s0, a0
	lw	s7, CTL_CRUMBS(s0)
	li	t0, 0xd15c0001
	sw	t0, 0(s7)

	/* purge everything the stock kernel left in the caches */
	bal	flush
	nop
	li	t0, 0xd15c0002
	sw	t0, 0(s7)

	/* continue from the KSEG0 alias: cached execution and copying are ~50x faster */
	bal	here
	nop
here:	li	t0, 0x1fffffff
	and	ra, ra, t0
	lui	t0, 0x8000
	or	ra, ra, t0
	addiu	ra, ra, cached - here
	jr	ra
	nop

	/* walk the page list: pairs (src, dst) as KSEG0 addresses; dst == 0 → src is the next list page; src == 0 → end */
cached:
	lw	s1, CTL_LIST(s0)
copy_page:
	lw	t0, 0(s1)
	beqz	t0, copied
	lw	t1, 4(s1)
	bnez	t1, 2f
	nop
	move	s1, t0
	b	copy_page
	nop
2:	li	t2, 4096
3:	lw	t3, 0(t0)
	lw	t4, 4(t0)
	lw	t5, 8(t0)
	lw	t6, 12(t0)
	sw	t3, 0(t1)
	sw	t4, 4(t1)
	sw	t5, 8(t1)
	sw	t6, 12(t1)
	addiu	t0, t0, 16
	addiu	t2, t2, -16
	bnez	t2, 3b
	addiu	t1, t1, 16
	b	copy_page
	addiu	s1, s1, 8

copied:
	li	t0, 0xd15c0003
	sw	t0, 0(s7)
	bal	flush
	nop

	/* verify: 32-bit sum of each segment, read back through KSEG1 */
	lw	s2, CTL_NSEG(s0)
	addiu	s3, s0, CTL_SEG
	addiu	s4, s7, 16
	li	s5, 0
4:	beqz	s2, verified
	lw	t0, 0(s3)
	lw	t1, 4(s3)
	lw	t2, 8(s3)
	li	t3, 0
	lui	t4, 0xa000
	or	t0, t0, t4
5:	beqz	t1, 6f
	nop
	lw	t4, 0(t0)
	addu	t3, t3, t4
	addiu	t0, t0, 4
	b	5b
	addiu	t1, t1, -4
6:	sw	t3, 0(s4)
	beq	t3, t2, 7f
	nop
	li	s5, 1
7:	addiu	s4, s4, 4
	addiu	s3, s3, 12
	b	4b
	addiu	s2, s2, -1

verified:
	beqz	s5, 8f
	nop

	/* compare each copied page with its source through KSEG1: crumbs+0x80 bad pages, bad words, source sum;
	   from +0x90 up to 32 records (dst, src, first bad offset, got, want, bad words) */
	li	a0, 320
	bal	wdt
	nop
	lw	s1, CTL_LIST(s0)
	addiu	s2, s7, 0x90
	li	s3, 0
	li	s4, 0
	li	s5, 32
	li	v0, 0
	lui	t5, 0x2000
10:	lw	t0, 0(s1)
	beqz	t0, 19f
	lw	t1, 4(s1)
	bnez	t1, 11f
	nop
	move	s1, t0
	b	10b
	nop
11:	addu	t0, t0, t5
	addu	t1, t1, t5
	li	t2, 4096
	li	t6, 0
12:	lw	t3, 0(t0)
	lw	t4, 0(t1)
	addu	v0, v0, t3
	beq	t3, t4, 14f
	nop
	bnez	t6, 13f
	nop
	li	a1, 4096
	subu	a1, a1, t2
	move	a2, t4
	move	a3, t3
13:	addiu	t6, t6, 1
14:	addiu	t0, t0, 4
	addiu	t2, t2, -4
	bnez	t2, 12b
	addiu	t1, t1, 4
	beqz	t6, 15f
	nop
	addiu	s3, s3, 1
	beqz	s5, 15f
	addu	s4, s4, t6
	lw	t0, 0(s1)
	lw	t1, 4(s1)
	sw	t1, 0(s2)
	sw	t0, 4(s2)
	sw	a1, 8(s2)
	sw	a2, 12(s2)
	sw	a3, 16(s2)
	sw	t6, 20(s2)
	addiu	s2, s2, 24
	addiu	s5, s5, -1
15:	b	10b
	addiu	s1, s1, 8
19:	sw	s3, 0x80(s7)
	sw	s4, 0x84(s7)
	sw	v0, 0x88(s7)

	li	t0, 0xd15cbad0
	sw	t0, 0(s7)
	li	a0, 16
	bal	wdt
	nop
9:	b	9b
	nop

8:	li	t0, 0xd15c0004
	sw	t0, 0(s7)
	lw	a0, CTL_WDT(s0)
	bal	wdt
	nop
	lw	t9, CTL_ENTRY(s0)
	lw	a0, CTL_REGS(s0)
	lw	a1, CTL_REGS+4(s0)
	lw	a2, CTL_REGS+8(s0)
	lw	a3, CTL_REGS+12(s0)
	li	t0, 0xd15c0005
	sw	t0, 0(s7)
	sync
	jr.hb	t9
	nop

/* write back + invalidate L1D and L2, invalidate L1I, all by index over KSEG0 */
flush:
	lui	t0, 0x8000
	lw	t1, CTL_DSIZE(s0)
	lw	t2, CTL_DLINE(s0)
	addu	t1, t1, t0
1:	cache	0x01, 0(t0)
	addu	t0, t0, t2
	sltu	t3, t0, t1
	bnez	t3, 1b
	nop
	sync
	lui	t0, 0x8000
	lw	t1, CTL_SSIZE(s0)
	lw	t2, CTL_SLINE(s0)
	beqz	t1, 3f
	addu	t1, t1, t0
2:	cache	0x03, 0(t0)
	addu	t0, t0, t2
	sltu	t3, t0, t1
	bnez	t3, 2b
	nop
	sync
3:	lui	t0, 0x8000
	lw	t1, CTL_ISIZE(s0)
	lw	t2, CTL_ILINE(s0)
	addu	t1, t1, t0
4:	cache	0x00, 0(t0)
	addu	t0, t0, t2
	sltu	t3, t0, t1
	bnez	t3, 4b
	nop
	sync
	jr.hb	ra
	nop

/* (re)arm the TCU watchdog: ungate the TCU clock (CLKGR0 bit 18), RTC 32768 Hz / 1024 = 32 ticks/s; a0 = 0 stops it */
wdt:
	li	t0, 0xb0000020
	lw	t1, 0(t0)
	li	t2, ~(1 << 18)
	and	t1, t1, t2
	sw	t1, 0(t0)
	li	t0, TCU
	sw	zero, 0x04(t0)
	beqz	a0, 1f
	nop
	li	t1, (5 << 3) | (1 << 1)
	sw	t1, 0x0c(t0)
	sw	a0, 0x00(t0)
	sw	zero, 0x08(t0)
	lui	t1, 1
	sw	t1, 0x3c(t0)
	li	t1, 1
	sw	t1, 0x04(t0)
1:	sync
	jr	ra
	nop

dj_stub_end:
