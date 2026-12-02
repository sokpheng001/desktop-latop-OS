/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * HAL interrupts and timer for PCs (include/hal.h). Interrupt numbers are the CPU's
 * vectors (32-255). x86 delivers each vector to its own entry, so "claiming" an
 * interrupt returns the vector that just arrived, and "completing" it signals the end
 * of interrupt to the local APIC. The local APIC cannot mask a vector, so a disabled
 * vector is acknowledged and dropped here. The counter is the time-stamp counter.
 */

#include "arch/x86_64/cpu.h"
#include "arch/x86_64/lapic.h"
#include "hal.h"
#include "irq.h"

static bool enabled[X86_VECTORS];
static int arrived = -1;
static u64 pic_spurious;

void x86_irq_entry(u64 vector)
{
	/* Spurious interrupts need no end-of-interrupt (Intel SDM Vol. 3A, 11.9). */
	if (vector == LAPIC_VEC_SPURIOUS)
		return;
	if (vector >= LAPIC_VEC_PIC_FIRST && vector <= LAPIC_VEC_PIC_LAST) {
		pic_spurious++;
		return;
	}
	if (!enabled[vector]) {
		lapic_eoi();
		return;
	}
	arrived = (int)vector;
	irq_dispatch();
}

int hal_irq_claim(u32 *token)
{
	int v = arrived;

	arrived = -1;
	if (v >= 0)
		*token = (u32)v;
	return v;
}

void hal_irq_complete(u32 token)
{
	(void)token;
	lapic_eoi();
}

void hal_irq_enable(u32 irq)
{
	if (irq < X86_EXC_COUNT || irq >= X86_VECTORS)
		return;
	enabled[irq] = true;
	if (irq == LAPIC_VEC_TIMER)
		lapic_timer_mask(false);
}

void hal_irq_disable(u32 irq)
{
	if (irq < X86_EXC_COUNT || irq >= X86_VECTORS)
		return;
	enabled[irq] = false;
	if (irq == LAPIC_VEC_TIMER)
		lapic_timer_mask(true);
}

void hal_irq_raise(u32 irq)
{
	if (irq >= X86_EXC_COUNT && irq < X86_VECTORS)
		lapic_send_self((u8)irq);
}

u32 hal_irq_count(void)
{
	return X86_VECTORS;
}

u32 hal_timer_irq(void)
{
	return LAPIC_VEC_TIMER;
}

void hal_timer_start(u32 hz)
{
	lapic_timer_start(hz);
	if (enabled[LAPIC_VEC_TIMER])
		lapic_timer_mask(false);
}

/* The APIC timer reloads itself in periodic mode: nothing to clear or schedule. */
void hal_timer_ack(void)
{
}

u64 hal_counter(void)
{
	u32 lo, hi;

	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((u64)hi << 32) | lo;
}

u64 hal_counter_freq(void)
{
	return lapic_tsc_hz();
}
