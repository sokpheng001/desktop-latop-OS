/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * The parts of the architecture interface (include/arch.h) the portable kernel's
 * interrupt, timer and thread code needs on x86_64: interrupt masking through RFLAGS.IF,
 * waiting for interrupts, new thread stacks, and address space switching.
 */

#include "arch.h"
#include "arch/x86_64/mem.h"

#define RFLAGS_IF (1ul << 9)

/* Callee-saved registers that arch_context_switch pops (context.S), in pop order. */
#define CONTEXT_REGS 6

extern char x86_thread_trampoline[];

void arch_irq_enable(void)
{
	__asm__ volatile("sti" : : : "memory");
}

void arch_irq_disable(void)
{
	__asm__ volatile("cli" : : : "memory");
}

unsigned long arch_irq_save(void)
{
	unsigned long flags;

	__asm__ volatile("pushfq\n\tpopq %0\n\tcli" : "=r"(flags) : : "memory");
	return flags;
}

void arch_irq_restore(unsigned long flags)
{
	if (flags & RFLAGS_IF)
		arch_irq_enable();
}

/*
 * HLT waits for an interrupt only if interrupts are on; like WFI it must also return
 * when one is pending but masked, so the caller can unmask it. STI;HLT is atomic (the
 * CPU takes interrupts only after the instruction following STI): no wake-up is lost.
 */
void arch_wait_for_interrupt(void)
{
	unsigned long flags = arch_irq_save();

	__asm__ volatile("sti\n\thlt" : : : "memory");
	if (!(flags & RFLAGS_IF))
		arch_irq_disable();
}

void arch_halt(void)
{
	for (;;)
		__asm__ volatile("cli\n\thlt");
}

/*
 * The new stack, from the top: an empty slot (so the trampoline's call leaves the
 * stack 16-byte aligned, as the ABI requires), the trampoline as return address, then
 * the callee-saved registers, r15 lowest: r12 = start, r13 = arg, the rest 0.
 */
uptr arch_context_init(uptr stack_top, void (*start)(void *), void *arg)
{
	u64 *sp = (u64 *)(stack_top & ~(uptr)15);

	*--sp = 0;
	*--sp = (u64)(uptr)x86_thread_trampoline;
	*--sp = 0;		  /* rbp */
	*--sp = 0;		  /* rbx */
	*--sp = (u64)(uptr)start; /* r12 */
	*--sp = (u64)(uptr)arg;	  /* r13 */
	*--sp = 0;		  /* r14 */
	*--sp = 0;		  /* r15 */
	return (uptr)sp;
}

/* Only the kernel's space exists on x86_64 so far; a space is a top-level table. */
void arch_mmu_switch(uptr space)
{
	u64 root = space ? (u64)space : x86_mmu_kernel_root();

	__asm__ volatile("movq %0, %%cr3" : : "r"(root) : "memory");
}
