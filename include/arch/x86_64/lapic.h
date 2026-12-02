/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * The local APIC of the boot CPU: its timer, interrupt acknowledgement and interrupts
 * sent to itself (arch/x86_64/lapic.c).
 */

#ifndef OS001_ARCH_X86_64_LAPIC_H
#define OS001_ARCH_X86_64_LAPIC_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Vectors the local APIC uses for itself. Vectors 0xe0-0xef are where the masked legacy
 * PIC would deliver (only spurious interrupts can still arrive there). */
#define LAPIC_VEC_TIMER	    0x20
#define LAPIC_VEC_PIC_FIRST 0xe0
#define LAPIC_VEC_PIC_LAST  0xef
#define LAPIC_VEC_SPURIOUS  0xff

/*
 * Masks the legacy PIC, maps and enables the local APIC, and measures the APIC timer and
 * the time-stamp counter against the 8254 timer. Returns false if there is no local
 * APIC; nothing is changed then.
 */
bool lapic_init(void);

/* Signal the end of the interrupt being handled. */
void lapic_eoi(void);

/* Send vector to this CPU (a self-IPI). */
void lapic_send_self(u8 vector);

/* Periodic timer interrupts on LAPIC_VEC_TIMER at hz; masked until lapic_timer_mask(false). */
void lapic_timer_start(u32 hz);
void lapic_timer_mask(bool masked);

/* Measured frequencies: APIC timer input (after its divider) and time-stamp counter. */
u64 lapic_timer_hz(void);
u64 lapic_tsc_hz(void);

/* This CPU's local APIC ID and version register. */
u32 lapic_id(void);
u32 lapic_version(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_LAPIC_H */
