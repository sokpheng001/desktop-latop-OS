/*
 * Project: Wyrm OS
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

/*
 * The key store through system calls, as on AArch64: seal 32 bytes in a stack buffer
 * and open them again; a changed message, another handle, a read-only buffer and an
 * over-long one refused; a destroyed key refused; the per-program key limit; the keys
 * still held are the kernel's to wipe. Exits 8, or 100 + the failed check (in r15).
 */
	.equ	VAULT_LEN, 32
	.global user_vault_start, user_vault_end
user_vault_start:
	mov	$1, %r15d
	sys	SYS_KEY_NEW
	cmp	$-SYS_EAGAIN, %rax
	jne	1f
	print	vault_weak_msg, vault_weak_len
	exit	8
1:	test	%rax, %rax
	jle	vault_fail
	mov	%rax, %r12
	mov	$2, %r15d
	sys	SYS_KEY_NEW
	test	%rax, %rax
	jle	vault_fail
	sub	$128, %rsp
	mov	%rsp, %rbx

	/* The data goes after the room for the nonce. */
	lea	vault_data(%rip), %rsi
	lea	SYS_KEY_DATA_OFFSET(%rbx), %rdi
	mov	$VAULT_LEN, %ecx
	cld
	rep movsb

	mov	$3, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$VAULT_LEN, %edx
	sys	SYS_KEY_SEAL
	test	%rax, %rax
	jnz	vault_fail
	mov	$4, %r15d
	call	vault_compare
	je	vault_fail		/* sealed data must differ from the data */
	mov	$5, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$(VAULT_LEN + SYS_KEY_OVERHEAD), %edx
	sys	SYS_KEY_OPEN
	cmp	$VAULT_LEN, %rax
	jne	vault_fail
	mov	$6, %r15d
	call	vault_compare
	jne	vault_fail		/* opened data must equal the data */
	print	vault_ok_msg, vault_ok_len

	/* Sealed again, one byte changed: refused. */
	mov	$7, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$VAULT_LEN, %edx
	sys	SYS_KEY_SEAL
	test	%rax, %rax
	jnz	vault_fail
	xorb	$1, 20(%rbx)
	mov	$8, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$(VAULT_LEN + SYS_KEY_OVERHEAD), %edx
	sys	SYS_KEY_OPEN
	cmp	$-SYS_EBADMSG, %rax
	jne	vault_fail
	print	vault_changed_msg, vault_changed_len

	/* Another handle (same slot, other generation), read-only and over-long buffers. */
	mov	$9, %r15d
	lea	0x100(%r12), %rdi
	mov	%rbx, %rsi
	mov	$(VAULT_LEN + SYS_KEY_OVERHEAD), %edx
	sys	SYS_KEY_OPEN
	cmp	$-SYS_EBADF, %rax
	jne	vault_fail
	mov	$10, %r15d
	mov	%r12, %rdi
	lea	user_vault_start(%rip), %rsi
	mov	$VAULT_LEN, %edx
	sys	SYS_KEY_SEAL
	cmp	$-SYS_EFAULT, %rax
	jne	vault_fail
	mov	$11, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$(SYS_KEY_MAX_DATA + 1), %edx
	sys	SYS_KEY_SEAL
	cmp	$-SYS_E2BIG, %rax
	jne	vault_fail
	print	vault_refused_msg, vault_refused_len

	/* Destroyed: the handle is dead. */
	mov	$12, %r15d
	mov	%r12, %rdi
	sys	SYS_KEY_DESTROY
	test	%rax, %rax
	jnz	vault_fail
	mov	$13, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$VAULT_LEN, %edx
	sys	SYS_KEY_SEAL
	cmp	$-SYS_EBADF, %rax
	jne	vault_fail
	print	vault_destroyed_msg, vault_destroyed_len

	/* Holding one key, SYS_KEY_PER_PROGRAM - 1 more are allowed, then -ENOSPC. */
	mov	$14, %r15d
	xor	%r14d, %r14d
2:	sys	SYS_KEY_NEW
	test	%rax, %rax
	jle	3f
	inc	%r14d
	cmp	$20, %r14d
	jb	2b
3:	cmp	$-SYS_ENOSPC, %rax
	jne	vault_fail
	cmp	$(SYS_KEY_PER_PROGRAM - 1), %r14d
	jne	vault_fail
	print	vault_limit_msg, vault_limit_len
	add	$128, %rsp
	exit	8

/* ZF set if the VAULT_LEN bytes at rbx + 12 equal vault_data. */
vault_compare:
	lea	vault_data(%rip), %rsi
	lea	SYS_KEY_DATA_OFFSET(%rbx), %rdi
	mov	$VAULT_LEN, %ecx
	cld
	repe cmpsb
	ret

vault_fail:
	lea	100(%r15), %rdi
	sys	SYS_EXIT
	ud2

vault_data:	.ascii "Kept secret by the Wyrm OS kernel"
vault_weak_msg:	.ascii "[user] no keys yet: the random generator is not strong\n"
	.equ	vault_weak_len, . - vault_weak_msg
vault_ok_msg:	.ascii "[user] key sealed and opened its data\n"
	.equ	vault_ok_len, . - vault_ok_msg
vault_changed_msg: .ascii "[user] changed sealed data refused\n"
	.equ	vault_changed_len, . - vault_changed_msg
vault_refused_msg: .ascii "[user] other handles and bad buffers refused\n"
	.equ	vault_refused_len, . - vault_refused_msg
vault_destroyed_msg: .ascii "[user] destroyed key refused\n"
	.equ	vault_destroyed_len, . - vault_destroyed_msg
vault_limit_msg: .ascii "[user] key limit per program enforced\n"
	.equ	vault_limit_len, . - vault_limit_msg
user_vault_end:

/*
 * Files: opens HELLO.TXT (asked for in lower case), reads it in 40-byte pieces and
 * checks how it starts, checks that bad calls are refused and the open-file limit
 * holds, lists the root directory, then drops the files permission: opening, listing,
 * and reading a file still open, must be refused. Exits with the number of bytes read, or 1000 plus the failing step.
 */
	.global user_files_start, user_files_end
user_files_start:
	sub	$128, %rsp
	mov	%rsp, %rbx
	mov	$1, %r15d
	lea	files_name(%rip), %rdi
	mov	$files_name_len, %esi
	sys	SYS_OPEN
	test	%rax, %rax
	js	files_fail
	mov	%rax, %r12
	xor	%r13d, %r13d
1:	mov	$2, %r15d
	mov	%r12, %rdi
	lea	64(%rbx), %rsi
	mov	$40, %edx
	sys	SYS_READ
	test	%rax, %rax
	js	files_fail
	jz	3f
	test	%r13, %r13
	jnz	2f
	mov	$3, %r15d		/* the first piece: how the file starts */
	lea	files_head(%rip), %rsi
	lea	64(%rbx), %rdi
	mov	$files_head_len, %ecx
	cld
	repe cmpsb
	jne	files_fail
2:	add	%rax, %r13
	jmp	1b
3:	print	files_read_msg, files_read_len

	mov	$4, %r15d		/* into read-only memory (its code) */
	mov	%r12, %rdi
	lea	user_files_start(%rip), %rsi
	mov	$8, %edx
	sys	SYS_READ
	cmp	$-SYS_EFAULT, %rax
	jne	files_fail
	mov	$5, %r15d		/* a descriptor never opened */
	mov	$7, %edi
	mov	%rbx, %rsi
	mov	$8, %edx
	sys	SYS_READ
	cmp	$-SYS_EBADF, %rax
	jne	files_fail
	mov	$6, %r15d
	lea	files_missing(%rip), %rdi
	mov	$files_missing_len, %esi
	sys	SYS_OPEN
	cmp	$-SYS_ENOENT, %rax
	jne	files_fail
	mov	$7, %r15d
	lea	files_missing(%rip), %rdi
	mov	$(SYS_NAME_MAX + 1), %esi
	sys	SYS_OPEN
	cmp	$-SYS_ENAMETOOLONG, %rax
	jne	files_fail
	mov	$8, %r15d		/* a name outside its memory */
	xor	%edi, %edi
	mov	$9, %esi
	sys	SYS_OPEN
	cmp	$-SYS_EFAULT, %rax
	jne	files_fail
	mov	$9, %r15d
	mov	%r12, %rdi
	sys	SYS_CLOSE
	test	%rax, %rax
	jnz	files_fail
	mov	$10, %r15d
	mov	%r12, %rdi
	sys	SYS_CLOSE
	cmp	$-SYS_EBADF, %rax
	jne	files_fail
	print	files_bad_msg, files_bad_len

	/* Listing: HELLO.TXT is among at least three entries. */
	xor	%r14d, %r14d
	xor	%ebp, %ebp
6:	mov	$15, %r15d
	mov	%r14, %rdi
	lea	64(%rbx), %rsi
	mov	$SYS_LIST_MAX, %edx
	sys	SYS_LIST
	test	%rax, %rax
	js	files_fail
	jz	8f
	inc	%r14
	cmp	$files_hello_len, %rax
	jne	6b
	lea	files_hello(%rip), %rsi
	lea	64(%rbx), %rdi
	mov	$files_hello_len, %ecx
	cld
	repe cmpsb
	jne	6b
	mov	$1, %ebp
	jmp	6b
8:	mov	$16, %r15d
	test	%ebp, %ebp
	jz	files_fail
	cmp	$3, %r14
	jb	files_fail
	mov	$17, %r15d		/* a buffer too small for the name */
	xor	%edi, %edi
	lea	64(%rbx), %rsi
	mov	$2, %edx
	sys	SYS_LIST
	cmp	$-SYS_E2BIG, %rax
	jne	files_fail
	mov	$18, %r15d		/* into read-only memory */
	xor	%edi, %edi
	lea	user_files_start(%rip), %rsi
	mov	$SYS_LIST_MAX, %edx
	sys	SYS_LIST
	cmp	$-SYS_EFAULT, %rax
	jne	files_fail
	print	files_list_msg, files_list_len

	mov	$SYS_FILES_PER_PROGRAM, %r14d
5:	mov	$11, %r15d
	lea	files_name(%rip), %rdi
	mov	$files_name_len, %esi
	sys	SYS_OPEN
	test	%rax, %rax
	js	files_fail
	mov	%rax, %r12
	dec	%r14d
	jnz	5b
	mov	$12, %r15d
	lea	files_name(%rip), %rdi
	mov	$files_name_len, %esi
	sys	SYS_OPEN
	cmp	$-SYS_EMFILE, %rax
	jne	files_fail
	print	files_limit_msg, files_limit_len

	mov	$PERM_FILES, %edi
	sys	SYS_PERM_DROP
	mov	$13, %r15d
	lea	files_name(%rip), %rdi
	mov	$files_name_len, %esi
	sys	SYS_OPEN
	cmp	$-SYS_EPERM, %rax
	jne	files_fail
	mov	$14, %r15d
	mov	%r12, %rdi
	mov	%rbx, %rsi
	mov	$8, %edx
	sys	SYS_READ
	cmp	$-SYS_EPERM, %rax
	jne	files_fail
	mov	$19, %r15d
	xor	%edi, %edi
	lea	64(%rbx), %rsi
	mov	$SYS_LIST_MAX, %edx
	sys	SYS_LIST
	cmp	$-SYS_EPERM, %rax
	jne	files_fail
	print	files_dropped_msg, files_dropped_len
	mov	%r13, %rdi
	sys	SYS_EXIT
files_fail:
	lea	1000(%r15), %rdi
	sys	SYS_EXIT
	ud2

files_name:	.ascii "hello.txt"
	.equ	files_name_len, . - files_name
files_missing:	.ascii "MISSING.TXTXX"	/* 11 bytes, then more for the long name */
	.equ	files_missing_len, 11
files_head:	.ascii "Project: Wyrm OS"
	.equ	files_head_len, . - files_head
files_hello:	.ascii "HELLO.TXT"
	.equ	files_hello_len, . - files_hello
files_list_msg:	.ascii "[user] listed the root directory\n"
	.equ	files_list_len, . - files_list_msg
files_read_msg:	.ascii "[user] read HELLO.TXT in pieces\n"
	.equ	files_read_len, . - files_read_msg
files_bad_msg:	.ascii "[user] bad file calls refused\n"
	.equ	files_bad_len, . - files_bad_msg
files_limit_msg: .ascii "[user] open file limit enforced\n"
	.equ	files_limit_len, . - files_limit_msg
files_dropped_msg: .ascii "[user] files closed to it after dropping the permission\n"
	.equ	files_dropped_len, . - files_dropped_msg
user_files_end:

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
