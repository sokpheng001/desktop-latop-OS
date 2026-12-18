/*
 * Project: Wyrm OS
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * HELLO.BIN: the first program loaded from disk. Prints a greeting and exits with its
 * argument plus one, so the kernel can tell it ran with the argument it was given.
 * Built as a flat binary (see user/README.md): position-independent (adr only) and
 * reaching the kernel only through svc.
 */

#include "syscall.h"

	.text
	.balign 4
	.global _start
_start:
	mov	x19, x0			/* keep the argument across the system call */
	adr	x0, msg
	mov	x1, #msg_len
	mov	x8, #SYS_WRITE
	svc	#0
	add	x0, x19, #1
	mov	x8, #SYS_EXIT
	svc	#0
1:	b	1b			/* exit does not return */

msg:	.ascii	"Hello from HELLO.BIN, loaded from disk!\n"
	.equ	msg_len, . - msg
