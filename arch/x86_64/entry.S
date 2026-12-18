/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * x86_64 kernel entry. The UEFI loader jumps here in 64-bit long mode with the
 * firmware's identity mapping still active, interrupts off, and the struct boot_info
 * address in %rdi (System V calling convention). The kernel switches to its own stack
 * and calls x86_start(boot_info), which never returns.
 */

	.section .text.entry, "ax"
	.code64
	.global _start
_start:
	cli
	leaq	boot_stack_top(%rip), %rsp
	xorl	%ebp, %ebp		/* end of the frame chain for debuggers */
	call	x86_start		/* %rdi still holds the boot_info pointer */
1:	hlt
	jmp	1b

	/* 16 KiB, above an unmapped guard page (arch/x86_64/kernel.ld). */
	.section .stack, "aw", @nobits
	.balign 16
	.skip	16384
