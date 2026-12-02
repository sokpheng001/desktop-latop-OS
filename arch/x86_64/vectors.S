/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Entry code for the 32 CPU exception vectors. The CPU pushes SS, RSP, RFLAGS, CS and
 * RIP, and an error code for some vectors only (Intel SDM Vol. 3A, sections 6.12-6.15).
 * Each stub makes the frame uniform (a 0 error code where the CPU gives none) and adds
 * its vector; the common code saves the general registers as struct x86_frame
 * (include/arch/x86_64/cpu.h) and calls x86_exception_handler(frame).
 */

#include "arch/x86_64/cpu.h"

/* Vectors with a CPU error code: #DF, #TS, #NP, #SS, #GP, #PF, #AC, #CP, #VC, #SX. */
#define HAS_ERROR(v) ((v) == 8 || ((v) >= 10 && (v) <= 14) || (v) == 17 || (v) == 21 || \
		      (v) == 29 || (v) == 30)

	.macro	exc_stub vec
	.balign	16
exc_stub_\vec:
	.if	!HAS_ERROR(\vec)
	pushq	$0
	.endif
	pushq	$\vec
	jmp	exc_common
	.endm

	.text
	.code64

	.irp	v, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	exc_stub \v
	.endr

exc_common:
	/* Pushed in reverse field order: rax ends up highest, r15 at the frame's start. */
	pushq	%rax
	pushq	%rbx
	pushq	%rcx
	pushq	%rdx
	pushq	%rsi
	pushq	%rdi
	pushq	%rbp
	pushq	%r8
	pushq	%r9
	pushq	%r10
	pushq	%r11
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	/*
	 * The CPU aligns RSP to 16 bytes before pushing its frame (SDM Vol. 3A, 6.14.2);
	 * with 22 eight-byte words on top it is still 16-byte aligned for the call, as the
	 * System V ABI requires.
	 */
	movq	%rsp, %rdi
	cld
	call	x86_exception_handler
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%r11
	popq	%r10
	popq	%r9
	popq	%r8
	popq	%rbp
	popq	%rdi
	popq	%rsi
	popq	%rdx
	popq	%rcx
	popq	%rbx
	popq	%rax
	addq	$16, %rsp		/* vector and error code */
	iretq

	/* Stub addresses, in vector order, for the IDT (arch/x86_64/idt.c). */
	.section .rodata
	.balign	8
	.global	x86_exc_stubs
x86_exc_stubs:
	.irp	v, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	.quad	exc_stub_\v
	.endr

	.section .note.GNU-stack, "", @progbits
