/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Thread switching on x86_64 (include/arch.h). Only the registers the System V AMD64
 * ABI makes callee-saved (rbx, rbp, r12-r15) need saving: a switch is an ordinary call,
 * so the caller has already saved the others.
 */

#include "arch/x86_64/cpu.h"

	.text
	.code64

	/* void arch_context_switch(uptr *save_sp, uptr new_sp) */
	.global	arch_context_switch
arch_context_switch:
	pushq	%rbp
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rsp, (%rdi)
	movq	%rsi, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	popq	%rbp
	ret

	/*
	 * A new thread's first switch "returns" here with start in r12 and its argument in
	 * r13 (arch_context_init, arch/x86_64/arch.c). start never returns.
	 */
	.global	x86_thread_trampoline
x86_thread_trampoline:
	movq	%r13, %rdi
	call	*%r12
	ud2

/*
 * void arch_enter_user(uptr entry, uptr sp, u64 arg): IRETQ to ring 3 at entry on stack
 * sp, interrupts on, arg in RDI, every other register zero (no kernel value leaks).
 */
	.global	arch_enter_user
arch_enter_user:
	cli
	pushq	$(X86_SEL_USER_DATA | 3)
	pushq	%rsi
	pushq	$X86_USER_RFLAGS
	pushq	$(X86_SEL_USER_CODE | 3)
	pushq	%rdi
	movq	%rdx, %rdi
	xorl	%eax, %eax
	xorl	%ebx, %ebx
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	xorl	%esi, %esi
	xorl	%ebp, %ebp
	xorl	%r8d, %r8d
	xorl	%r9d, %r9d
	xorl	%r10d, %r10d
	xorl	%r11d, %r11d
	xorl	%r12d, %r12d
	xorl	%r13d, %r13d
	xorl	%r14d, %r14d
	xorl	%r15d, %r15d
	iretq

	.section .note.GNU-stack, "", @progbits
