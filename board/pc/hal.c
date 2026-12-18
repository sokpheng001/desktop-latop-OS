/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * HAL interrupts and timer for PCs (include/hal.h). Interrupt numbers are the CPU's
 * vectors (32-255); device interrupts come through the I/O APICs, global system
 * interrupt g on vector PC_VEC_GSI_BASE + g (include/arch/x86_64/pc_irq.h). x86 delivers each
 * vector to its own entry, so "claiming" an interrupt returns the vector that just arrived, and
 * "completing" it signals the end of interrupt to the local APIC. The local APIC cannot mask a
 * vector, so a disabled vector is acknowledged and dropped here. The counter is the time-stamp
 * counter. Power off and restart go through ACPI (arch/x86_64/acpi.c), with the classic PC
 * ways to restart after it.
 */

#include "arch/x86_64/cpu.h"
#include "arch/x86_64/ioapic.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/pc_irq.h"
#include "arch.h"
#include "arch/x86_64/acpi.h"
#include "drivers/i8042.h"
#include "drivers/uart16550.h"
#include "compiler.h"
#include "hal.h"
#include "irq.h"
#include "lib/kprintf.h"

#define RESET_WAIT_MS 1000u /* how long the keyboard controller's reset may take */

static bool enabled[X86_VECTORS];
static int arrived = -1;
static u64 pic_spurious;
static volatile u64 dropped;

u64 pc_irq_dropped(void)
{
	return dropped;
}
static const struct acpi_info *acpi;
static u32 gsi_count;

u32 pc_irq_init(const struct acpi_info *info)
{
	u32 n = ioapic_init(info);
	u32 max = PC_VEC_GSI_LAST - PC_VEC_GSI_BASE + 1;

	acpi = info;
	gsi_count = n > max ? max : n;
	return gsi_count;
}

u32 pc_isa_irq(u32 n)
{
	if (!acpi || n >= ACPI_ISA_IRQS || acpi->isa_gsi[n] >= gsi_count)
		return 0;
	return PC_VEC_GSI_BASE + acpi->isa_gsi[n];
}

static bool is_gsi_vector(u32 v)
{
	return v >= PC_VEC_GSI_BASE && v - PC_VEC_GSI_BASE < gsi_count;
}

/*
 * Polarity and trigger of a GSI: from the MADT when an ISA IRQ is overridden onto it;
 * else ISA inputs (0-15) are edge-triggered and active high, and the rest (PCI) level-
 * triggered and active low (ACPI 6.5, 5.2.12.5).
 */
static u32 gsi_flags(u32 gsi)
{
	for (u32 i = 0; i < ACPI_ISA_IRQS; i++)
		if (acpi->isa_gsi[i] == gsi)
			return acpi->isa_flags[i];
	return gsi < ACPI_ISA_IRQS ? 0 : ACPI_IRQ_LEVEL | ACPI_IRQ_ACTIVE_LOW;
}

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
		dropped++;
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
	else if (is_gsi_vector(irq))
		ioapic_route(irq - PC_VEC_GSI_BASE, (u8)irq, gsi_flags(irq - PC_VEC_GSI_BASE),
			     (u8)lapic_id());
}

void hal_irq_disable(u32 irq)
{
	if (irq < X86_EXC_COUNT || irq >= X86_VECTORS)
		return;
	enabled[irq] = false;
	if (irq == LAPIC_VEC_TIMER)
		lapic_timer_mask(true);
	else if (is_gsi_vector(irq))
		ioapic_mask(irq - PC_VEC_GSI_BASE);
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

void hal_console_putc(char c)
{
	uart16550_putc(UART16550_COM1, c);
}

int hal_console_getc(void)
{
	return uart16550_getc(UART16550_COM1);
}

void hal_poweroff(void)
{
	if (acpi)
		acpi_poweroff(&acpi->power);
}

/* Restart: the FADT's reset register, then the keyboard controller's reset line, then a
 * triple fault (an interrupt with an empty IDT: the CPU shuts down and the chipset
 * restarts it, Intel SDM Vol. 3A, 6.15 "Double Fault Exception"). */
void hal_reboot(void)
{
	static const struct {
		u16 limit;
		u64 base;
	} ATTR_PACKED empty_idt = {0, 0};

	if (acpi)
		acpi_reset(&acpi->power);
	arch_irq_disable();
	kprintf("Restart: trying the keyboard controller\n");
	i8042_reset_cpu();
	u64 start = hal_counter();

	while (hal_counter() - start < hal_counter_freq() / 1000 * RESET_WAIT_MS)
		__asm__ volatile("pause");
	kprintf("Restart: trying a triple fault\n");
	__asm__ volatile("lidt %0; int3" ::"m"(empty_idt));
}
