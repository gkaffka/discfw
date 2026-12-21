// SPDX-License-Identifier: GPL-2.0
/*
 * kexec-lite for the stock FiiO 4.4.94 kernel, which has no kexec. Built without kernel headers: the only import is
 * kallsyms_lookup_name; struct module layout and vermagic are copied from the stock modules.
 *
 * Reads /tmp/dj/conf:
 *   seg PATH DST        load file PATH to physical DST (page aligned)
 *   avoid START END     physical range the staging pages must not use (e.g. the new kernel's bss)
 *   entry ADDR          jump target (KSEG0)
 *   a0..a3 VALUE        registers at entry
 *   wdt TICKS           watchdog timeout after the jump, 32 ticks/s (0 = off); it is armed for 10 s while jumping
 *   probe 1             only print CP0 state and the last jump's breadcrumbs (with wdt: then arm it, to test resets)
 */
typedef unsigned int u32;
typedef long long loff_t;

#define KSEG0(p) ((u32)(p) | 0x80000000u)
#define KSEG1(p) ((u32)(p) | 0xa0000000u)
#define PHYS(v) ((u32)(v) & 0x1fffffffu)
#define LOW_END 0x10000u
#define STUB_AT 0x1000u
#define CTL_AT 0x6000u
#define CRUMBS_AT 0x7000u
#define GFP 0x24002c0u /* GFP_KERNEL | __GFP_NOWARN (4.4) */
#define MAXSEG 8
#define MAXAVOID 8
#define PER_LIST 511
#define IS_ERR(p) ((unsigned long)(p) >= (unsigned long)-4095)

extern unsigned long kallsyms_lookup_name(const char *name);
extern char dj_stub_start[], dj_stub_entry[], dj_stub_park[], dj_stub_end[];

struct seg {
	u32 dst, len, sum;
};

struct ctl {
	u32 entry, regs[4], list, dsize, dline, ssize, sline, isize, iline, crumbs, wdt, nseg;
	struct seg seg[MAXSEG];
};

static int (*pk)(const char *fmt, ...);
static void *(*k_filp_open)(const char *name, int flags, unsigned short mode);
static int (*k_kernel_read)(void *file, loff_t off, char *addr, unsigned long count);
static int (*k_filp_close)(void *file, void *id);
static loff_t (*k_vfs_llseek)(void *file, loff_t off, int whence);
static unsigned long (*k_get_free_pages)(u32 gfp, u32 order);
static void (*k_free_pages)(unsigned long addr, u32 order);
static int (*k_smp_call_function)(void (*func)(void *), void *info, int wait);

static struct ctl c;
static u32 avoid[MAXAVOID][2], navoid;
static char conf[4096];
static u32 *list_head, *list_cur, list_n;
static u32 rejected;
static u32 own_lo, own_hi, own_k, own_hits, own_early, all_hits, all_early;
static int probe;

#define MFC0(reg, sel) ({ u32 __v; __asm__ volatile("mfc0 %0, $" #reg ", " #sel : "=r"(__v)); __v; })

static int resolve(void)
{
	pk = (void *)kallsyms_lookup_name("printk");
	k_filp_open = (void *)kallsyms_lookup_name("filp_open");
	k_kernel_read = (void *)kallsyms_lookup_name("kernel_read");
	k_filp_close = (void *)kallsyms_lookup_name("filp_close");
	k_vfs_llseek = (void *)kallsyms_lookup_name("vfs_llseek");
	k_get_free_pages = (void *)kallsyms_lookup_name("__get_free_pages");
	k_free_pages = (void *)kallsyms_lookup_name("free_pages");
	k_smp_call_function = (void *)kallsyms_lookup_name("smp_call_function");
	return pk && k_filp_open && k_kernel_read && k_filp_close && k_vfs_llseek && k_get_free_pages && k_free_pages &&
	       k_smp_call_function;
}

static int overlaps(u32 a, u32 b)
{
	u32 i;

	if (a < LOW_END)
		return 1;
	for (i = 0; i < navoid; i++)
		if (a < avoid[i][1] && b > avoid[i][0])
			return 1;
	for (i = 0; i < c.nseg; i++)
		if (a < c.seg[i].dst + c.seg[i].len && b > c.seg[i].dst)
			return 1;
	return a < own_hi && b > own_lo;
}

static u32 *page_alloc(void)
{
	for (;;) {
		u32 p = k_get_free_pages(GFP, 0), a = PHYS(p);

		if (!p)
			return 0;
		if (!overlaps(a, a + 4096))
			return (u32 *)p;
		if (a < own_hi && a + 4096 > own_lo) {
			own_hits++;
			if ((a - own_lo) >> 12 < own_k)
				own_early++;
		}
		*(u32 *)p = rejected;
		rejected = p;
	}
}

static void release(void)
{
	u32 *l = list_head;

	while (rejected) {
		u32 next = *(u32 *)rejected;

		k_free_pages(rejected, 0);
		rejected = next;
	}
	while (l) {
		u32 *next = 0, i;

		for (i = 0; i <= PER_LIST && l[2 * i]; i++) {
			if (!l[2 * i + 1]) {
				next = (u32 *)l[2 * i];
				break;
			}
			k_free_pages(l[2 * i], 0);
		}
		k_free_pages((u32)l, 0);
		l = next;
	}
	list_head = 0;
}

static int list_add(u32 src, u32 dst)
{
	if (!list_cur || list_n == PER_LIST) {
		u32 *n = page_alloc(), i;

		if (!n)
			return -12;
		for (i = 0; i < 1024; i++)
			n[i] = 0;
		if (list_cur) {
			list_cur[2 * list_n] = (u32)n;
			list_cur[2 * list_n + 1] = 0;
		} else {
			list_head = n;
		}
		list_cur = n;
		list_n = 0;
	}
	list_cur[2 * list_n] = src;
	list_cur[2 * list_n + 1] = dst;
	list_n++;
	return 0;
}

static int read_file(const char *path, char *buf, u32 len)
{
	void *f = k_filp_open(path, 0, 0);
	int n;

	if (IS_ERR(f))
		return (int)(long)f;
	n = k_kernel_read(f, 0, buf, len);
	k_filp_close(f, 0);
	return n;
}

static int load_seg(const char *path, u32 dst)
{
	struct seg *s = &c.seg[c.nseg];
	void *f;
	loff_t size;
	u32 off = 0;
	int err = 0;

	if (c.nseg == MAXSEG || (dst & 4095))
		return -22;
	f = k_filp_open(path, 0, 0);
	if (IS_ERR(f))
		return (int)(long)f;
	size = k_vfs_llseek(f, 0, 2);
	if (size <= 0 || size > 0x10000000) {
		k_filp_close(f, 0);
		return -22;
	}
	own_lo = dst;
	own_hi = dst + (((u32)size + 4095) & ~4095u);
	own_hits = own_early = 0;
	s->dst = dst;
	s->len = 0;
	s->sum = 0;
	for (;;) {
		u32 *p, i;
		int n;

		own_k = off >> 12;
		p = page_alloc();
		if (!p) {
			err = -12;
			break;
		}
		n = k_kernel_read(f, off, (char *)p, 4096);
		if (n <= 0) {
			k_free_pages((u32)p, 0);
			err = n;
			break;
		}
		for (i = n; i < 4096; i++)
			((char *)p)[i] = 0;
		for (i = 0; i < (u32)(n + 3) / 4; i++)
			s->sum += p[i];
		s->len = off + ((n + 3) & ~3);
		err = list_add((u32)p, KSEG0(dst + off));
		if (err || n < 4096)
			break;
		off += 4096;
	}
	k_filp_close(f, 0);
	own_lo = own_hi = 0;
	all_hits += own_hits;
	all_early += own_early;
	if (!err)
		c.nseg++;
	pk("\0016discjump: %s -> %08x len %u sum %08x, refused %u pages in its own range (%u before their use)\n", path,
	   dst, s->len, s->sum, own_hits, own_early);
	return err;
}

static u32 hex(const char **p)
{
	u32 v = 0;

	while (**p == ' ')
		(*p)++;
	if ((*p)[0] == '0' && ((*p)[1] == 'x' || (*p)[1] == 'X'))
		*p += 2;
	for (;; (*p)++) {
		char ch = **p;

		if (ch >= '0' && ch <= '9')
			v = v * 16 + ch - '0';
		else if (ch >= 'a' && ch <= 'f')
			v = v * 16 + ch - 'a' + 10;
		else if (ch >= 'A' && ch <= 'F')
			v = v * 16 + ch - 'A' + 10;
		else
			return v;
	}
}

static int word(const char **p, const char *w)
{
	const char *s = *p;

	while (*w)
		if (*s++ != *w++)
			return 0;
	if (*s != ' ')
		return 0;
	*p = s;
	return 1;
}

static int parse(void)
{
	const char *p = conf;
	int err = 0;

	while (*p && !err) {
		if (word(&p, "seg")) {
			char path[128];
			u32 i = 0;

			while (*p == ' ')
				p++;
			while (*p && *p != ' ' && *p != '\n' && i < sizeof(path) - 1)
				path[i++] = *p++;
			path[i] = 0;
			err = load_seg(path, hex(&p));
		} else if (word(&p, "avoid") && navoid < MAXAVOID) {
			avoid[navoid][0] = hex(&p);
			avoid[navoid][1] = hex(&p);
			navoid++;
		} else if (word(&p, "entry")) {
			c.entry = hex(&p);
		} else if (p[0] == 'a' && p[1] >= '0' && p[1] <= '3' && p[2] == ' ') {
			u32 r = p[1] - '0';

			p += 2;
			c.regs[r] = hex(&p);
		} else if (word(&p, "wdt")) {
			c.wdt = hex(&p);
		} else if (word(&p, "probe")) {
			probe = hex(&p);
		}
		while (*p && *p != '\n')
			p++;
		while (*p == '\n')
			p++;
	}
	return err;
}

static void caches(void)
{
	u32 c1 = MFC0(16, 1), c2 = MFC0(16, 2), s, l, a;

	s = (c1 >> 22) & 7, l = (c1 >> 19) & 7, a = (c1 >> 16) & 7;
	c.iline = l ? 2u << l : 0;
	c.isize = (s == 7 ? 32 : 64u << s) * c.iline * (a + 1);
	s = (c1 >> 13) & 7, l = (c1 >> 10) & 7, a = (c1 >> 7) & 7;
	c.dline = l ? 2u << l : 0;
	c.dsize = (s == 7 ? 32 : 64u << s) * c.dline * (a + 1);
	l = (c2 >> 4) & 15, s = (c2 >> 8) & 15, a = c2 & 15;
	if (l >= 1 && l <= 7 && s <= 7 && (a == 7 || a == 15)) {
		c.sline = 2u << l;
		c.ssize = (64u << s) * c.sline * (a + 1);
	} else {
		c.sline = 32;
		c.ssize = 1u << 20;
	}
}

static void report(void)
{
	volatile u32 *cr = (u32 *)KSEG1(CRUMBS_AT);
	u32 i;

	pk("\0016discjump: prid %08x ebase %08x status %08x intctl %08x cause %08x\n", MFC0(15, 0), MFC0(15, 1),
	   MFC0(12, 0), MFC0(12, 1), MFC0(13, 0));
	pk("\0016discjump: config0-7 %08x %08x %08x %08x %08x %08x %08x %08x\n", MFC0(16, 0), MFC0(16, 1), MFC0(16, 2),
	   MFC0(16, 3), MFC0(16, 4), MFC0(16, 5), MFC0(16, 6), MFC0(16, 7));
	pk("\0016discjump: L1I %u/%u L1D %u/%u L2 %u/%u\n", c.isize, c.iline, c.dsize, c.dline, c.ssize, c.sline);
	pk("\0016discjump: crumbs %08x %08x %08x %08x | %08x %08x %08x %08x | parked %08x %08x mailbox %08x %08x\n",
	   cr[0], cr[1], cr[2], cr[3], cr[4], cr[5], cr[6], cr[7], cr[1016], cr[1017], cr[1020], cr[1021]);
	for (i = 0; i < c.nseg; i++)
		pk("\0016discjump: seg %u dst %08x len %u sum %08x\n", i, c.seg[i].dst, c.seg[i].len, c.seg[i].sum);
}

static void wdt_arm(u32 ticks)
{
	volatile u32 *t = (u32 *)0xb0002000u, *clkgr0 = (u32 *)0xb0000020u;

	*clkgr0 &= ~(1u << 18);
	t[1] = 0;
	t[3] = (5 << 3) | (1 << 1);
	t[0] = ticks;
	t[2] = 0;
	t[15] = 1 << 16;
	t[1] = 1;
}

/* the stock DPU keeps scanning out across the jump; stop it here, as stock's own suspend does, while its clocks run */
static u32 dpu_stop(void)
{
	volatile u32 *ctrl = (u32 *)0xb3052000u, *st = (u32 *)0xb3052004u;
	u32 i;

	if (*(volatile u32 *)0xb0000020u & (1u << 23) || !(*st & 1))
		return 0;
	*ctrl = 1;
	for (i = 0; i < 400; i++)
		(void)*st;
	*ctrl = 2;
	for (i = 0; i < 4000000 && (*st & 1); i++)
		;
	return *st | 0xd0000000u;
}

static void park(void *info)
{
	void (*loop)(void) = (void *)KSEG0(STUB_AT + (dj_stub_park - dj_stub_start));

	(void)info;
	__asm__ volatile("di; ehb" ::: "memory");
	loop();
}

static int init(void)
{
	volatile u32 *cr = (u32 *)KSEG1(CRUMBS_AT), *dst = (u32 *)KSEG1(STUB_AT);
	u32 *src = (u32 *)dj_stub_start, n = (dj_stub_end - dj_stub_start + 3) / 4, i, cpu;
	void (*stub)(struct ctl *);
	int err;

	if (!resolve())
		return -2;
	err = read_file("/tmp/dj/conf", conf, sizeof(conf) - 1);
	if (err < 0) {
		pk("\0013discjump: no /tmp/dj/conf (%d)\n", err);
		return err;
	}
	conf[err] = 0;
	caches();
	err = parse();
	if (err || probe || !c.entry || !c.nseg || !list_head) {
		report();
		release();
		if (probe && c.wdt)
			wdt_arm(c.wdt);
		return err ? err : -11;
	}
	err = list_add(0, 0);
	if (err) {
		release();
		return err;
	}
	if (STUB_AT + n * 4 > CTL_AT) {
		release();
		return -27;
	}
	c.list = (u32)list_head;
	c.crumbs = KSEG1(CRUMBS_AT);
	report();
	for (i = 0; i < n; i++)
		dst[i] = src[i];
	for (i = 0; i < sizeof(c) / 4; i++)
		((volatile u32 *)KSEG1(CTL_AT))[i] = ((u32 *)&c)[i];
	for (i = 0; i < 1024; i++)
		cr[i] = 0;
	cr[24] = all_hits;
	cr[25] = all_early;
	pk("\0016discjump: DPU %08x, jumping to %08x\n", dpu_stop(), c.entry);
	wdt_arm(320);
	k_smp_call_function(park, 0, 0);
	__asm__ volatile("di; ehb" ::: "memory");
	cpu = MFC0(15, 1) & 0x3ff;
	cr[1] = 0xc0de0000 | cpu;
	for (i = 0; i < 10000000 && cr[1016 + !cpu] != 0x7a2c; i++)
		;
	cr[2] = cr[1016 + !cpu];
	stub = (void *)KSEG1(STUB_AT + (dj_stub_entry - dj_stub_start));
	if (cpu == 0)
		stub((struct ctl *)KSEG1(CTL_AT));
	cr[1020] = (u32)stub;
	park(0);
	return 0;
}

struct module_layout {
	char state_list[12];
	char name[60];
	char pad1[0xd4 - 72];
	int (*init)(void);
	char pad2[0x160 - 0xd8];
};

__attribute__((section(".gnu.linkonce.this_module"), aligned(32), used)) struct module_layout __this_module = {
	.name = "discjump",
	.init = init,
};

__attribute__((section(".modinfo"), used, aligned(1))) static const char modinfo[] =
	"license=GPL\0depends=\0vermagic=4.4.94 SMP preempt mod_unload MIPS32_R2 32BIT ";
