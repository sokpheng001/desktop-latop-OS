/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Built-in kernel self-tests, selected at build time with make KERNEL_TEST=<name>.
 */

#ifndef OS001_SELFTEST_H
#define OS001_SELFTEST_H

#ifndef __ASSEMBLY__

/* Runs the self-test this kernel was built with, if any. Normal builds do nothing. */
void selftest_run(void);

/* Takes every free page, writes it and gives it back (kernel/selftest_pmm.c). */
void selftest_pmm(void);

/* Stack buffer overflow, heap overflow and thread stack overflow
 * (kernel/selftest_hardening.c); each must end in a halt. */
void selftest_smash(void);
void selftest_heapsmash(void);
void selftest_kstack(void);

/* Runs user programs, good and bad, twice; memory must come back (kernel/selftest_user.c). */
void selftest_user(void);

/* Reads a line typed by the test harness and prints it back (kernel/selftest_keyboard.c). */
void selftest_keyboard(void);

/* Prints where the pointer is at each button press the test harness makes
 * (kernel/selftest_pointer.c). */
void selftest_pointer(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_SELFTEST_H */
