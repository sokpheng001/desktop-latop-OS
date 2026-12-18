/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * AArch64 implementation of the architecture interface (include/arch.h).
 */

#include "arch.h"
#include "arch/aarch64/sysregs.h"
#include "types.h"

unsigned int arch_current_el(void)
{
	u64 el;

	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	return (unsigned int)((el >> CURRENTEL_EL_SHIFT) & CURRENTEL_EL_MASK);
}

/* ID_AA64ISAR0_EL1.RNDR, bits [63:60]: 1 if RNDR and RNDRRS exist (FEAT_RNG, Armv8.5). */
#define ISAR0_RNDR_SHIFT 60
#define ISAR0_RNDR_MASK	 0xful
#define RNDR_TRIES	 10

u64 arch_random_seed(const char **source)
{
	u64 isar0, v, ok;

	__asm__ volatile("mrs %0, id_aa64isar0_el1" : "=r"(isar0));
	if ((isar0 >> ISAR0_RNDR_SHIFT) & ISAR0_RNDR_MASK) {
		/* RNDR (s3_3_c2_c4_0) sets PSTATE.Z when it has no value ready: try again. */
		for (int i = 0; i < RNDR_TRIES; i++) {
			__asm__ volatile("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne"
					 : "=r"(v), "=r"(ok)
					 :
					 : "cc");
			if (ok) {
				*source = "RNDR";
				return v;
			}
		}
	}
	__asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(v));
	*source = "counter (weak)";
	return v;
}

bool arch_random_strong(u64 *value, const char **source)
{
	u64 isar0, ok;

	__asm__ volatile("mrs %0, id_aa64isar0_el1" : "=r"(isar0));
	if (!((isar0 >> ISAR0_RNDR_SHIFT) & ISAR0_RNDR_MASK))
		return false;
	/* RNDRRS (s3_3_c2_c4_1) reseeds from the entropy source before it answers; RNDR
	 * (s3_3_c2_c4_0) may answer from its generator. Both set PSTATE.Z when they have
	 * no value (Arm ARM, the RNDR and RNDRRS register descriptions). */
	for (int i = 0; i < RNDR_TRIES; i++) {
		__asm__ volatile("mrs %0, s3_3_c2_c4_1\n\tcset %1, ne"
				 : "=r"(*value), "=r"(ok)
				 :
				 : "cc");
		if (ok) {
			*source = "RNDRRS";
			return true;
		}
	}
	for (int i = 0; i < RNDR_TRIES; i++) {
		__asm__ volatile("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne"
				 : "=r"(*value), "=r"(ok)
				 :
				 : "cc");
		if (ok) {
			*source = "RNDR";
			return true;
		}
	}
	return false;
}

void arch_halt(void)
{
	/* Mask all interrupts so nothing wakes this core into code that expects a live system. */
	__asm__ volatile("msr daifset, #0xf" ::: "memory");
	for (;;)
		__asm__ volatile("wfe");
}

void arch_irq_enable(void)
{
	__asm__ volatile("msr daifclr, #2" ::: "memory"); /* clear PSTATE.I */
}

void arch_irq_disable(void)
{
	__asm__ volatile("msr daifset, #2" ::: "memory");
}

unsigned long arch_irq_save(void)
{
	u64 daif;

	__asm__ volatile("mrs %0, daif\n"
			 "msr daifset, #2"
			 : "=r"(daif)::"memory");
	return (unsigned long)daif;
}

void arch_irq_restore(unsigned long flags)
{
	__asm__ volatile("msr daif, %0" ::"r"((u64)flags) : "memory");
}

void arch_wait_for_interrupt(void)
{
	__asm__ volatile("wfi" ::: "memory");
}

void arch_set_kernel_stack(uptr top)
{
	(void)top; /* an exception from EL0 uses SP_EL1, which is the thread's own stack */
}

/* No PAN on the Cortex-A72 (Armv8.0): the range check is the only guard. */
void arch_user_access_begin(void)
{
}

void arch_user_access_end(void)
{
}

/* Arm lists the Cortex-A72 as not affected by Meltdown (variant 3). */
bool arch_user_allowed(const char **why)
{
	*why = "";
	return true;
}
