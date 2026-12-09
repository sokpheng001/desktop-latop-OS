/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * i8042 PS/2 controller with a keyboard on its first port (drivers/i8042/i8042.c).
 */

#ifndef OS001_DRIVERS_I8042_H
#define OS001_DRIVERS_I8042_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Finds and sets up the controller and its keyboard, with keyboard interrupts on and
 * scancode translation to set 1. Returns false, leaving the keyboard off, if there is
 * no controller or it fails its self-test. Interrupts must be off.
 */
bool i8042_init(void);

/* Reads every byte the controller holds and feeds the keyboard layer; call from the
 * keyboard interrupt (ISA IRQ 1). */
void i8042_irq(void);

/* Pulse the CPU reset line through the controller's output port (command 0xfe), the
 * classic PC way to restart; returns if nothing happened (no controller). */
void i8042_reset_cpu(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_I8042_H */
