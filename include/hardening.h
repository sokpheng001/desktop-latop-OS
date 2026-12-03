/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel self-protection that is not tied to one subsystem (kernel/hardening.c): for now
 * the stack canary that -fstack-protector-strong checks before a function returns.
 */

#ifndef OS001_HARDENING_H
#define OS001_HARDENING_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Choose a random stack canary. Must be the first call of the kernel's entry function,
 * before any function that checks the canary has started. Returns what the value came
 * from (arch_random_seed), for the boot report.
 */
const char *hardening_init(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_HARDENING_H */
