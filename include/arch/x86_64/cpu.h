/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * x86_64 CPU setup: the kernel's own GDT (with a TSS for the spare exception stacks) and
 * IDT, and the register frame the exception entry code saves (arch/x86_64/vectors.S).
 */

#ifndef OS001_ARCH_X86_64_CPU_H
#define OS001_ARCH_X86_64_CPU_H

/* GDT selectors (index * 8; arch/x86_64/gdt.c). User data comes before user code, the
 * order SYSRET expects (Intel SDM Vol. 2B, SYSRET). */
#define X86_SEL_KERNEL_CODE 0x08
#define X86_SEL_KERNEL_DATA 0x10
#define X86_SEL_USER_DATA   0x18
#define X86_SEL_USER_CODE   0x20
#define X86_SEL_TSS	    0x28

/* Not a CPU vector: the frame x86_syscall_entry builds for a system call. */
#define X86_VEC_SYSCALL 0x100

/* RFLAGS a program starts with and returns to: IF set, bit 1 (always 1), nothing else. */
#define X86_USER_RFLAGS 0x202

/* Interrupt stack table slots (1-based, as in an IDT gate) for exceptions that must not
 * use the stack they interrupted: it may be the broken one. */
#define X86_IST_DOUBLE_FAULT  1
#define X86_IST_NMI	      2
#define X86_IST_MACHINE_CHECK 3
#define X86_IST_COUNT	      3

/* Interrupt vectors, and the distance between their entry stubs (vectors.S). */
#define X86_VECTORS   256
#define X86_STUB_SIZE 16

/* CPU exception vectors (Intel SDM Vol. 3A, Table 6-1). */
#define X86_EXC_COUNT	      32
#define X86_VEC_NMI	      2
#define X86_VEC_DOUBLE_FAULT  8
#define X86_VEC_PAGE_FAULT    14
#define X86_VEC_MACHINE_CHECK 18

#ifndef __ASSEMBLY__

#include "compiler.h"
#include "types.h"

/*
 * Saved by vectors.S, lowest address first: the general registers it pushes, the vector
 * and error code (0 when the CPU gives none), then what the CPU itself pushes.
 */
struct x86_frame {
	u64 r15, r14, r13, r12, r11, r10, r9, r8;
	u64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
	u64 vector, error;
	u64 rip, cs, rflags, rsp, ss;
};

/* Loads the GDT, TSS and IDT; afterwards every CPU exception is reported by the kernel. */
void x86_cpu_init(void);

void x86_gdt_init(void);
void x86_idt_init(void);
void x86_exception_handler(struct x86_frame *frame);

/* Called for every vector from 32 up (board/pc/hal.c), with interrupts off. */
void x86_irq_entry(u64 vector);

/* Set up the SYSCALL instruction's entry (arch/x86_64/syscall.c). */
void x86_syscall_init(void);

/* A system call or an exception from user mode (ring 3). */
void x86_syscall(struct x86_frame *frame);
void x86_user_exception(struct x86_frame *frame, const char *what, u64 addr) ATTR_NORETURN;

/* Point TSS.RSP0, the stack for interrupts from ring 3, at top. */
void x86_tss_set_rsp0(u64 top);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_CPU_H */
