/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * HELLO.BIN for x86_64: the same program as user/aarch64/hello.S. Prints a greeting and
 * exits with its argument plus one. Built as a flat binary (see user/README.md):
 * position-independent (RIP-relative addresses only) and reaching the kernel only
 * through SYSCALL (number in RAX, arguments in RDI and RSI; RCX and R11 are lost).
 */

#include "syscall.h"

	.text
	.global _start
_start:
	mov	%rdi, %rbx		/* keep the argument across the system call */
	lea	msg(%rip), %rdi
	mov	$msg_len, %esi
	mov	$SYS_WRITE, %eax
	syscall
	lea	1(%rbx), %rdi
	mov	$SYS_EXIT, %eax
	syscall
1:	jmp	1b			/* exit does not return */

msg:	.ascii	"Hello from HELLO.BIN, loaded from disk!\n"
	.equ	msg_len, . - msg
