// SPDX-License-Identifier: GPL-2.0
/*
 * FiiO's 4.4.94 panel driver powers the ST77916 up and sends its setup only while a static flag is 0, so an fb unblank
 * after a powerdown leaves the panel dead. This clears the flag: the next unblank does the full setup. The flag has no
 * unique symbol, so its address comes from the driver's code. Built without kernel headers, like discjump.
 *
 * It never stays loaded: init returns -ECANCELED when the flag is clear, -ENODEV for a driver it does not know.
 */
typedef unsigned int u32;

#define ENODEV 19
#define ECANCELED 158
#define OP(insn) ((insn) >> 16)
#define IMM(insn) ((insn) & 0xffff)
#define LUI_V0 0x3c02
#define LW_V0_V0 0x8c42
#define LW_S5_V0 0x8c55
#define BNEZ_V0 0x1440

extern unsigned long kallsyms_lookup_name(const char *name);

static int init(void)
{
	const u32 *on = (void *)kallsyms_lookup_name("panel_dev_power_on");
	const u32 *seq = (void *)kallsyms_lookup_name("panel_dev_set_sequence");
	volatile u32 *flag;

	if (!on || !seq || OP(on[0]) != LUI_V0 || OP(on[1]) != LW_V0_V0 || OP(on[2]) != BNEZ_V0)
		return -ENODEV;
	if (seq[1] != on[0] || OP(seq[3]) != LW_S5_V0 || IMM(seq[3]) != IMM(on[1]))
		return -ENODEV;
	flag = (void *)((IMM(on[0]) << 16) + (u32)(short)IMM(on[1]));
	if (*flag > 1)
		return -ENODEV;
	*flag = 0;
	__asm__ volatile("sync");
	return -ECANCELED;
}

struct module_layout {
	char state_list[12];
	char name[60];
	char pad1[0xd4 - 72];
	int (*init)(void);
	char pad2[0x160 - 0xd8];
};

__attribute__((section(".gnu.linkonce.this_module"), aligned(32), used)) struct module_layout __this_module = {
	.name = "panelcut",
	.init = init,
};

__attribute__((section(".modinfo"), used, aligned(1))) static const char modinfo[] =
	"license=GPL\0depends=\0vermagic=4.4.94 SMP preempt mod_unload MIPS32_R2 32BIT ";
