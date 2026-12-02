/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Thread switching on x86_64 (include/arch.h). Only the registers the System V AMD64
 * ABI makes callee-saved (rbx, rbp, r12-r15) need saving: a switch is an ordinary call,
 * so the caller has already saved the others.
 */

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

	.section .note.GNU-stack, "", @progbits
