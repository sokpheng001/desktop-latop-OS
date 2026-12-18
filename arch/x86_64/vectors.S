/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Entry code for all 256 interrupt vectors: the 32 CPU exceptions and the interrupts
 * above them. The CPU pushes SS, RSP, RFLAGS, CS and RIP, and an error code for some
 * exceptions only (Intel SDM Vol. 3A, sections 6.12-6.15). Each stub makes the frame
 * uniform (a 0 error code where the CPU gives none) and adds its vector; the common code
 * saves the general registers as struct x86_frame (include/arch/x86_64/cpu.h) and calls
 * x86_exception_handler(frame). The stubs are X86_STUB_SIZE bytes apart, so the IDT
 * finds stub v at x86_vector_stubs + v * X86_STUB_SIZE.
 */

#include "arch/x86_64/cpu.h"

/* Vectors with a CPU error code: #DF, #TS, #NP, #SS, #GP, #PF, #AC, #CP, #VC, #SX. */
#define HAS_ERROR(v) ((v) == 8 || ((v) >= 10 && (v) <= 14) || (v) == 17 || (v) == 21 || \
		      (v) == 29 || (v) == 30)

	.text
	.code64

	.balign	X86_STUB_SIZE
	.global	x86_vector_stubs
x86_vector_stubs:
	.set	vec, 0
	.rept	X86_VECTORS
	.if	!HAS_ERROR(vec)
	pushq	$0
	.endif
	pushq	$vec			/* 5-byte form from 128 on: no sign extension */
	jmp	exc_common
	/* Pads to the next slot; the assembler fails if a stub is longer than one. */
	.org	x86_vector_stubs + (vec + 1) * X86_STUB_SIZE, 0xcc
	.set	vec, vec + 1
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

/*
 * SYSCALL from user mode (Intel SDM Vol. 2B, SYSCALL): RCX holds the return address, R11
 * the program's RFLAGS, and RSP is still the user stack; IA32_FMASK has cleared IF, TF,
 * DF, NT and AC. Switch to the thread's kernel stack and build the frame an interrupt
 * from ring 3 would have pushed, so the common path saves the registers and returns
 * with IRETQ. IRETQ, not SYSRET: SYSRET to a non-canonical address faults in ring 0 on
 * Intel CPUs with the user's stack pointer loaded (CVE-2012-0217).
 * One core and IF clear: the two saved-stack variables cannot be overwritten meanwhile.
 */
	.global	x86_syscall_entry
x86_syscall_entry:
	movq	%rsp, x86_syscall_user_rsp(%rip)
	movq	x86_syscall_kernel_rsp(%rip), %rsp
	pushq	$(X86_SEL_USER_DATA | 3)
	pushq	x86_syscall_user_rsp(%rip)
	pushq	%r11
	pushq	$(X86_SEL_USER_CODE | 3)
	pushq	%rcx
	pushq	$0
	pushq	$X86_VEC_SYSCALL
	jmp	exc_common

	.section .note.GNU-stack, "", @progbits
