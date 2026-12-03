/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * User programs for the user-mode self-test on x86_64 (make KERNEL_TEST=user), the same
 * programs as arch/aarch64/user_selftest.S. They are only data inside the kernel image
 * (in .rodata, never executed there): user_spawn copies them into user pages, so they
 * must be position-independent (RIP-relative addresses only) and reach the kernel only
 * through SYSCALL (number in RAX, arguments in RDI, RSI, RDX; RCX and R11 are lost).
 */

#include "perm.h"
#include "syscall.h"

#if defined(KERNEL_TEST_USER)

.macro sys nr
	mov	$\nr, %eax
	syscall
.endm

.macro print label, len
	lea	\label(%rip), %rdi
	mov	$\len, %esi
	sys	SYS_WRITE
.endm

.macro exit code
	mov	$\code, %edi
	sys	SYS_EXIT
.endm

	.section .rodata.user, "a"

/* Says hello, yields, checks the kernel refuses a bad pointer and an unknown call, exits 7. */
	.global user_hello_start, user_hello_end
user_hello_start:
	print	hello_msg, hello_len
	sys	SYS_YIELD

	/* Address 0 is not this program's memory: write must fail with -EFAULT. */
	xor	%edi, %edi
	mov	$16, %esi
	sys	SYS_WRITE
	cmp	$-SYS_EFAULT, %rax
	jne	1f
	print	efault_msg, efault_len
1:
	/* No system call 99: must fail with -ENOSYS. */
	sys	99
	cmp	$-SYS_ENOSYS, %rax
	jne	2f
	print	enosys_msg, enosys_len
2:
	/* The stack is writable: push and pop through it. */
	mov	$0x5a, %rbx
	push	%rbx
	pop	%rcx
	cmp	%rbx, %rcx
	jne	3f
	print	stack_msg, stack_len
3:
	/* Terminal control bytes (ESC, BEL) must reach the console as '?'. */
	print	escape_msg, escape_len
	exit	7
	ud2

hello_msg:	.ascii "[user] hello from ring 3\n"
	.equ	hello_len, . - hello_msg
efault_msg:	.ascii "[user] bad pointer refused\n"
	.equ	efault_len, . - efault_msg
enosys_msg:	.ascii "[user] unknown call refused\n"
	.equ	enosys_len, . - enosys_msg
stack_msg:	.ascii "[user] stack works\n"
	.equ	stack_len, . - stack_msg
escape_msg:	.ascii "[user] control bytes \033[2J\007 filtered\n"
	.equ	escape_len, . - escape_msg
user_hello_end:

/* Writes over its own read-only code: must be killed, with the kernel still running. */
	.global user_bad_start, user_bad_end
user_bad_start:
	print	bad_msg, bad_len
	lea	user_bad_start(%rip), %rax
	movq	$0, (%rax)
	print	alive_msg, alive_len
	exit	0

bad_msg:	.ascii "[user] writing to my own code\n"
	.equ	bad_len, . - bad_msg
alive_msg:	.ascii "[user] write to code was allowed\n"
	.equ	alive_len, . - alive_msg
user_bad_end:

/*
 * Twins: two copies run at the same addresses in different address spaces. Each keeps
 * its argument in its own stack page across several switches, then exits with what it
 * reads back. Shared memory would make one twin return the other's value.
 */
	.global user_twin_start, user_twin_end
user_twin_start:
	mov	%rdi, %r12
	push	%rdi
	mov	$5, %r13d
1:	sys	SYS_YIELD
	dec	%r13d
	jnz	1b
	pop	%r14
	cmp	%r12, %r14
	jne	2f
	print	twin_msg, twin_len
2:	mov	%r14, %rdi
	sys	SYS_EXIT
	ud2

twin_msg:	.ascii "[user] twin kept its own memory\n"
	.equ	twin_len, . - twin_msg
user_twin_end:

/*
 * Started holding only PERM_CONSOLE (plus an unknown bit the kernel must ignore). Gives
 * console access up, then must be refused printing and unable to get it back. Exits 9
 * if every check passed, else the number of the check that failed.
 */
	.global user_perm_start, user_perm_end
user_perm_start:
	sys	SYS_PERM_GET
	cmp	$PERM_CONSOLE, %rax
	jne	1f
	print	perm_msg, perm_len

	mov	$PERM_CONSOLE, %edi
	sys	SYS_PERM_DROP
	test	%rax, %rax
	jnz	2f

	print	perm_fail_msg, perm_fail_len
	cmp	$-SYS_EPERM, %rax
	jne	3f

	/* Dropping nothing or everything must not bring any permission back. */
	xor	%edi, %edi
	sys	SYS_PERM_DROP
	test	%rax, %rax
	jnz	4f
	mov	$-1, %rdi
	sys	SYS_PERM_DROP
	test	%rax, %rax
	jnz	4f
	sys	SYS_PERM_GET
	test	%rax, %rax
	jnz	4f
	exit	9
1:	exit	1
2:	exit	2
3:	exit	3
4:	exit	4
	ud2

perm_msg:	.ascii "[user] holding the console permission only\n"
	.equ	perm_len, . - perm_msg
perm_fail_msg:	.ascii "[user] printed after giving up the console\n"
	.equ	perm_fail_len, . - perm_fail_msg
user_perm_end:

/*
 * Message passing. The server answers arg requests: each reply goes back to the
 * sender the kernel named (RAX) and carries the first word (RSI) plus one and the
 * second (RDX) unchanged. It also checks that a send to itself and to pid 0 are
 * refused, then exits with the number of requests answered (else 100 + the check).
 */
	.global user_server_start, user_server_end
user_server_start:
	mov	%rdi, %r12
	xor	%r13d, %r13d
1:	cmp	%r12, %r13
	je	2f
	sys	SYS_RECV
	mov	%rax, %rdi
	inc	%rsi
	sys	SYS_SEND
	test	%rax, %rax
	jnz	8f
	inc	%r13
	jmp	1b
2:	sys	SYS_GETPID
	mov	%rax, %rdi
	sys	SYS_SEND
	cmp	$-SYS_EDEADLK, %rax
	jne	9f
	xor	%edi, %edi
	sys	SYS_SEND
	cmp	$-SYS_ESRCH, %rax
	jne	9f
	print	server_msg, server_len
	mov	%r13, %rdi
	sys	SYS_EXIT
8:	exit	101
9:	exit	102
	ud2

server_msg:	.ascii "[user] server answered every request\n"
	.equ	server_len, . - server_msg
user_server_end:

/*
 * Client: sends three requests (i, own pid) to the server whose pid is arg, and checks
 * each reply comes from the server and carries (i + 1, own pid), so replies never go
 * to the wrong client. Exits 5, else the number of the failed check.
 */
	.global user_client_start, user_client_end
user_client_start:
	mov	%rdi, %r12
	sys	SYS_GETPID
	mov	%rax, %r14
	mov	$1, %r13d
1:	mov	%r12, %rdi
	mov	%r13, %rsi
	mov	%r14, %rdx
	sys	SYS_SEND
	test	%rax, %rax
	jnz	7f
	sys	SYS_RECV
	cmp	%r12, %rax
	jne	8f
	lea	1(%r13), %rcx
	cmp	%rcx, %rsi
	jne	9f
	cmp	%r14, %rdx
	jne	9f
	inc	%r13
	cmp	$3, %r13
	jbe	1b
	print	client_msg, client_len
	exit	5
7:	exit	1
8:	exit	2
9:	exit	3
	ud2

client_msg:	.ascii "[user] client got every reply\n"
	.equ	client_len, . - client_msg
user_client_end:

/* Yields a few times without ever receiving, then exits 0. */
	.global user_quitter_start, user_quitter_end
user_quitter_start:
	mov	$5, %r12d
1:	sys	SYS_YIELD
	dec	%r12d
	jnz	1b
	exit	0
	ud2
user_quitter_end:

/* Sends to the quitter (pid in arg), which never receives: must fail, exit 6. */
	.global user_lonely_start, user_lonely_end
user_lonely_start:
	mov	$1, %esi
	mov	$2, %edx
	sys	SYS_SEND
	cmp	$-SYS_ESRCH, %rax
	jne	1f
	print	lonely_msg, lonely_len
	exit	6
1:	exit	1
	ud2

lonely_msg:	.ascii "[user] send to an ended program failed\n"
	.equ	lonely_len, . - lonely_msg
user_lonely_end:

/* Runs an instruction only the kernel may use (cli): must be killed by #GP. */
	.global user_priv_start, user_priv_end
user_priv_start:
	cli
	exit	0
	ud2
user_priv_end:

/* Tries to read kernel memory (the kernel image): must be killed. */
	.global user_peek_start, user_peek_end
user_peek_start:
	mov	peek_addr(%rip), %rax
	mov	(%rax), %rax
	exit	0
	.balign 8
	.global user_peek_addr_offset
peek_addr:	.quad 0
user_peek_end:
	.equ	user_peek_addr_offset, peek_addr - user_peek_start

#endif
