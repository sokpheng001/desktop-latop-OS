/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * I/O APICs: route device interrupts (global system interrupts, GSIs) to vectors on the
 * boot CPU (arch/x86_64/ioapic.c).
 */

#ifndef OS001_ARCH_X86_64_IOAPIC_H
#define OS001_ARCH_X86_64_IOAPIC_H

#include "arch/x86_64/acpi.h"

#ifndef __ASSEMBLY__

/* Maps every I/O APIC in info and masks all its inputs. Returns the number of GSIs served
 * (from 0 to the highest), or 0 if there is none. */
u32 ioapic_init(const struct acpi_info *info);

/* Routes gsi to vector on the CPU with local APIC ID dest, with flags (ACPI_IRQ_*),
 * unmasked; or masks it. Return false if no I/O APIC serves gsi. */
bool ioapic_route(u32 gsi, u8 vector, u32 flags, u8 dest);
bool ioapic_mask(u32 gsi);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_IOAPIC_H */
