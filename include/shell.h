/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel shell: reads command lines from the keyboard and the serial console and
 * runs a few built-in commands (type "help").
 */

#ifndef WYRM_SHELL_H
#define WYRM_SHELL_H

#include "compiler.h"
#include "fs/fat32.h"

#ifndef __ASSEMBLY__

/* Prompt printed before each command line. */
#define SHELL_PROMPT "wyrm> "

/* Longest command line kept (longer input is ignored). */
#define SHELL_LINE 128u

/*
 * Run the shell forever on the calling thread. fs is the file system ls, cat and run
 * use (NULL if there is none). Between keys the CPU waits for interrupts.
 */
void shell_run(struct fat32 *fs) ATTR_NORETURN;

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_SHELL_H */
