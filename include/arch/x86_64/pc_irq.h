/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Device interrupt numbers on PCs (board/pc/hal.c): global system interrupt g of the
 * I/O APICs is HAL interrupt (vector) PC_VEC_GSI_BASE + g.
 */

#ifndef OS001_ARCH_X86_64_PC_IRQ_H
#define OS001_ARCH_X86_64_PC_IRQ_H

#include "arch/x86_64/acpi.h"

#ifndef __ASSEMBLY__

#define PC_VEC_GSI_BASE 0x30u
#define PC_VEC_GSI_LAST 0xdfu

/* Sets up the I/O APICs from the MADT. Returns the number of GSIs that have a vector. */
u32 pc_irq_init(const struct acpi_info *info);

/* HAL interrupt number of ISA IRQ n (after the MADT's overrides), or 0 if it has none. */
u32 pc_isa_irq(u32 n);

/* Interrupts that arrived on a disabled vector and were dropped (none should, once the
 * source is masked at its controller). */
u64 pc_irq_dropped(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_PC_IRQ_H */
