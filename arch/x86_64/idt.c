/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's Interrupt Descriptor Table and CPU exception reports. Every vector gets
 * an interrupt gate to its stub in vectors.S. Vectors 32-255 are interrupts and go to
 * x86_irq_entry; a CPU exception is reported with the registers needed to debug it, in
 * the same shape as on AArch64, and the system stops. All gates have DPL 0, so a user
 * program's INT instruction raises a #GP instead of entering the kernel.
 */

#include "arch/x86_64/cpu.h"
#include "compiler.h"
#include "lib/kprintf.h"

/* 64-bit interrupt gate (Intel SDM Vol. 3A, Figure 6-8). */
struct idt_gate {
	u16 offset_low;
	u16 selector;
	u8 ist;	 /* bits 2:0: interrupt stack table slot, 0 = current stack */
	u8 type; /* P, DPL, type */
	u16 offset_mid;
	u32 offset_high;
	u32 reserved;
} ATTR_PACKED;

/* Present, DPL 0, type 0xe (64-bit interrupt gate: interrupts are disabled on entry). */
#define GATE_INTERRUPT 0x8e
#define IDT_ENTRIES    256

struct idt_ptr {
	u16 limit;
	u64 base;
} ATTR_PACKED;

/* Error code of #GP, #NP, #SS, #TS (Intel SDM Vol. 3A, Figure 6-7): bit 1 = IDT. */
#define ERR_EXT		(1u << 0)
#define ERR_IDT		(1u << 1)
#define ERR_INDEX_SHIFT 3

/* #PF error code bits (Intel SDM Vol. 3A, Figure 4-12). */
#define PF_PRESENT (1u << 0)
#define PF_WRITE   (1u << 1)
#define PF_USER	   (1u << 2)
#define PF_RSVD	   (1u << 3)
#define PF_FETCH   (1u << 4)

extern const char x86_vector_stubs[];

static struct idt_gate idt[IDT_ENTRIES] ATTR_ALIGNED(16);

/* Mnemonic and name of each CPU exception (Intel SDM Vol. 3A, Table 6-1; AMD APM Vol. 2,
 * Table 8-1 for #VC and #SX). */
static const char *const exc_names[X86_EXC_COUNT][2] = {
    {"#DE", "Divide error"},
    {"#DB", "Debug"},
    {"NMI", "Non-maskable interrupt"},
    {"#BP", "Breakpoint (INT3)"},
    {"#OF", "Overflow"},
    {"#BR", "BOUND range exceeded"},
    {"#UD", "Invalid opcode"},
    {"#NM", "Device not available (FPU)"},
    {"#DF", "Double fault"},
    {"---", "Coprocessor segment overrun"},
    {"#TS", "Invalid TSS"},
    {"#NP", "Segment not present"},
    {"#SS", "Stack-segment fault"},
    {"#GP", "General protection"},
    {"#PF", "Page fault"},
    {"---", "Reserved"},
    {"#MF", "x87 floating-point error"},
    {"#AC", "Alignment check"},
    {"#MC", "Machine check"},
    {"#XM", "SIMD floating-point"},
    {"#VE", "Virtualization exception"},
    {"#CP", "Control protection"},
    {"---", "Reserved"},
    {"---", "Reserved"},
    {"---", "Reserved"},
    {"---", "Reserved"},
    {"---", "Reserved"},
    {"---", "Reserved"},
    {"#HV", "Hypervisor injection"},
    {"#VC", "VMM communication"},
    {"#SX", "Security exception"},
    {"---", "Reserved"},
};

static u8 ist_slot(unsigned int vector)
{
	switch (vector) {
	case X86_VEC_DOUBLE_FAULT:
		return X86_IST_DOUBLE_FAULT;
	case X86_VEC_NMI:
		return X86_IST_NMI;
	case X86_VEC_MACHINE_CHECK:
		return X86_IST_MACHINE_CHECK;
	default:
		return 0;
	}
}

void x86_idt_init(void)
{
	for (unsigned int v = 0; v < X86_VECTORS; v++) {
		u64 addr = (u64)(uptr)x86_vector_stubs + (u64)v * X86_STUB_SIZE;

		idt[v] = (struct idt_gate){
		    .offset_low = (u16)addr,
		    .selector = X86_SEL_KERNEL_CODE,
		    .ist = ist_slot(v),
		    .type = GATE_INTERRUPT,
		    .offset_mid = (u16)(addr >> 16),
		    .offset_high = (u32)(addr >> 32),
		};
	}

	struct idt_ptr ptr = {.limit = sizeof(idt) - 1, .base = (u64)idt};

	__asm__ volatile("lidt %0" : : "m"(ptr) : "memory");
}

void x86_cpu_init(void)
{
	x86_gdt_init();
	x86_idt_init();
}

static u64 read_cr(unsigned int n)
{
	u64 v = 0;

	switch (n) {
	case 0:
		__asm__ volatile("movq %%cr0, %0" : "=r"(v));
		break;
	case 2:
		__asm__ volatile("movq %%cr2, %0" : "=r"(v));
		break;
	case 3:
		__asm__ volatile("movq %%cr3, %0" : "=r"(v));
		break;
	case 4:
		__asm__ volatile("movq %%cr4, %0" : "=r"(v));
		break;
	}
	return v;
}

static bool has_selector_error(u64 vector)
{
	return vector == 10 || vector == 11 || vector == 12 || vector == 13;
}

/* Exceptions an instruction of the running program raises (Intel SDM Vol. 3A, 6.15). */
static bool caused_by_program(u64 v)
{
	return v == 0 || v == 1 || (v >= 3 && v <= 7) || (v >= 10 && v <= 14) || v == 16 ||
	       v == 17 || v == 19 || v == 21;
}

void x86_exception_handler(struct x86_frame *frame)
{
	u64 v = frame->vector;

	if (v == X86_VEC_SYSCALL) {
		x86_syscall(frame);
		return;
	}
	if (v >= X86_EXC_COUNT) {
		x86_irq_entry(v);
		return;
	}
	const char *const *name = exc_names[v < X86_EXC_COUNT ? v : X86_EXC_COUNT - 1];

	/* A fault the program itself caused ends that program only. NMIs, machine checks and
	 * double faults are never the program's doing: they get the full report below. */
	if ((frame->cs & 3) == 3 && caused_by_program(v))
		x86_user_exception(frame, name[1],
				   v == X86_VEC_PAGE_FAULT ? read_cr(2) : frame->rip);

	kprintf("\n*** Unexpected exception: %s %s (vector %lu)\n", name[0], name[1],
		(unsigned long)v);
	kprintf("Error:    0x%lx", (unsigned long)frame->error);
	if (v == X86_VEC_PAGE_FAULT) {
		u64 e = frame->error;

		kprintf("  %s, %s, %s mode%s\n",
			e & PF_PRESENT ? "protection violation" : "page not present",
			e & PF_FETCH ? "instruction fetch" : (e & PF_WRITE ? "write" : "read"),
			e & PF_USER ? "user" : "kernel", e & PF_RSVD ? ", reserved bit set" : "");
		kprintf("CR2:      %p  (the address that faulted)\n", (void *)read_cr(2));
	} else if (v == X86_VEC_DOUBLE_FAULT) {
		/* Often a page fault that could not be delivered: CR2 still names its address. */
		kprintf("\nCR2:      %p  (the last page fault's address)\n", (void *)read_cr(2));
	} else if (has_selector_error(v) && frame->error) {
		kprintf("  %s index %lu%s\n", frame->error & ERR_IDT ? "IDT" : "GDT/LDT",
			(unsigned long)(frame->error >> ERR_INDEX_SHIFT),
			frame->error & ERR_EXT ? ", external event" : "");
	} else {
		kprintf("\n");
	}
	kprintf("RIP:      %p  CS: 0x%lx  RFLAGS: %p\n", (void *)frame->rip,
		(unsigned long)frame->cs, (void *)frame->rflags);
	kprintf("RSP:      %p  SS: 0x%lx\n", (void *)frame->rsp, (unsigned long)frame->ss);
	kprintf("CR0:      %p  CR3: %p  CR4: %p\n", (void *)read_cr(0), (void *)read_cr(3),
		(void *)read_cr(4));
	kprintf("rax: %p  rbx: %p\n", (void *)frame->rax, (void *)frame->rbx);
	kprintf("rcx: %p  rdx: %p\n", (void *)frame->rcx, (void *)frame->rdx);
	kprintf("rsi: %p  rdi: %p\n", (void *)frame->rsi, (void *)frame->rdi);
	kprintf("rbp: %p  r8:  %p\n", (void *)frame->rbp, (void *)frame->r8);
	kprintf("r9:  %p  r10: %p\n", (void *)frame->r9, (void *)frame->r10);
	kprintf("r11: %p  r12: %p\n", (void *)frame->r11, (void *)frame->r12);
	kprintf("r13: %p  r14: %p\n", (void *)frame->r13, (void *)frame->r14);
	kprintf("r15: %p\n", (void *)frame->r15);
	kprintf("*** System halted.\n");
	for (;;)
		__asm__ volatile("cli; hlt");
}
