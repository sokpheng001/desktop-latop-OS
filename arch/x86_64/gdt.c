/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's Global Descriptor Table and Task State Segment, replacing the firmware's.
 * In 64-bit mode segments are flat; the GDT only sets privilege levels and the code
 * segment's long-mode bit, and the TSS holds the spare stacks of the interrupt stack table
 * (Intel SDM Vol. 3A, sections 3.4.5, 5.2.1 and 8.7).
 */

#include "arch/x86_64/cpu.h"
#include "compiler.h"

/* Segment descriptor bits (Intel SDM Vol. 3A, Figure 3-8). Base 0 and limit 0xfffff with
 * 4 KiB granularity: the whole address space. */
#define SEG_LIMIT_LOW	 0xffffull
#define SEG_TYPE_DATA_RW (0x2ull << 40)
#define SEG_TYPE_CODE_RX (0xaull << 40)
#define SEG_S		 (1ull << 44) /* code or data, not a system segment */
#define SEG_DPL(n)	 ((u64)(n) << 45)
#define SEG_P		 (1ull << 47)
#define SEG_LIMIT_HIGH	 (0xfull << 48)
#define SEG_L		 (1ull << 53) /* 64-bit code */
#define SEG_DB		 (1ull << 54)
#define SEG_G		 (1ull << 55)

#define SEG_FLAT	(SEG_LIMIT_LOW | SEG_LIMIT_HIGH | SEG_S | SEG_P | SEG_G)
#define SEG_CODE64(dpl) (SEG_FLAT | SEG_TYPE_CODE_RX | SEG_DPL(dpl) | SEG_L)
#define SEG_DATA(dpl)	(SEG_FLAT | SEG_TYPE_DATA_RW | SEG_DPL(dpl) | SEG_DB)

/* 64-bit TSS descriptor (Intel SDM Vol. 3A, Figure 8-4): 16 bytes, type 9 (available). */
#define TSS_TYPE_AVAILABLE (0x9ull << 40)

/* 64-bit TSS layout (Intel SDM Vol. 3A, Figure 8-11). */
struct x86_tss {
	u32 reserved0;
	u64 rsp[3]; /* stacks for a change to privilege level 0, 1, 2 */
	u64 reserved1;
	u64 ist[7]; /* interrupt stack table, slots 1-7 */
	u64 reserved2;
	u16 reserved3;
	u16 iomap_base; /* at or past the limit: no I/O permission bitmap */
} ATTR_PACKED;

struct x86_table_ptr {
	u16 limit;
	u64 base;
} ATTR_PACKED;

#define GDT_ENTRIES    7 /* null, 4 segments, the TSS (two entries) */
#define IST_STACK_SIZE 8192

static u64 gdt[GDT_ENTRIES] ATTR_ALIGNED(16);
static struct x86_tss tss ATTR_ALIGNED(16);
static u8 ist_stacks[X86_IST_COUNT][IST_STACK_SIZE] ATTR_ALIGNED(16);

void x86_gdt_init(void)
{
	u64 base = (u64)&tss;
	u64 limit = sizeof(tss) - 1;

	for (unsigned int i = 0; i < X86_IST_COUNT; i++)
		tss.ist[i] = (u64)&ist_stacks[i][IST_STACK_SIZE]; /* stacks grow down */
	tss.iomap_base = sizeof(tss);

	gdt[0] = 0;
	gdt[X86_SEL_KERNEL_CODE / 8] = SEG_CODE64(0);
	gdt[X86_SEL_KERNEL_DATA / 8] = SEG_DATA(0);
	gdt[X86_SEL_USER_DATA / 8] = SEG_DATA(3);
	gdt[X86_SEL_USER_CODE / 8] = SEG_CODE64(3);
	gdt[X86_SEL_TSS / 8] = (limit & 0xffff) | ((base & 0xffffff) << 16) | TSS_TYPE_AVAILABLE |
			       SEG_P | (((limit >> 16) & 0xf) << 48) |
			       (((base >> 24) & 0xff) << 56);
	gdt[X86_SEL_TSS / 8 + 1] = base >> 32;

	struct x86_table_ptr ptr = {.limit = sizeof(gdt) - 1, .base = (u64)gdt};

	/*
	 * Load the table, then the segment registers: CS through a far return (pushes the
	 * new CS and the address to continue at), the data segments directly. FS and GS get
	 * the null selector; the TSS is loaded last.
	 */
	__asm__ volatile("lgdt %0\n\t"
			 "pushq %1\n\t"
			 "leaq 1f(%%rip), %%rax\n\t"
			 "pushq %%rax\n\t"
			 "lretq\n"
			 "1:\n\t"
			 "movw %2, %%ax\n\t"
			 "movw %%ax, %%ds\n\t"
			 "movw %%ax, %%es\n\t"
			 "movw %%ax, %%ss\n\t"
			 "xorl %%eax, %%eax\n\t"
			 "movw %%ax, %%fs\n\t"
			 "movw %%ax, %%gs\n\t"
			 "ltr %w3"
			 :
			 : "m"(ptr), "i"(X86_SEL_KERNEL_CODE), "i"(X86_SEL_KERNEL_DATA),
			   "r"((u16)X86_SEL_TSS)
			 : "rax", "memory");
}

void x86_tss_set_rsp0(u64 top)
{
	tss.rsp[0] = top;
}
