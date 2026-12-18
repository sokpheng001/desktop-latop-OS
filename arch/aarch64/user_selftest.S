/*
 * Project: Wyrm OS
 * Date: 2026-11-26
 * Authors: kwan, oda, sokpheng001
 *
 * User programs for the user-mode self-test (make KERNEL_TEST=user). They are only
 * data inside the kernel image (in .rodata, never executed there): user_spawn copies
 * them into user pages, so they must be position-independent (adr, no absolute
 * addresses) and reach the kernel only through svc.
 */

#include "perm.h"
#include "syscall.h"

#if defined(KERNEL_TEST_USER)

.macro sys nr
	mov	x8, #\nr
	svc	#0
.endm

.macro print label, len
	adr	x0, \label
	mov	x1, #\len
	sys	SYS_WRITE
.endm

	.section .rodata.user, "a"
	.balign 4

/* Says hello, yields, checks the kernel refuses a bad pointer and an unknown call, exits 7. */
	.global user_hello_start, user_hello_end
user_hello_start:
	print	hello_msg, hello_len
	sys	SYS_YIELD

	/* Address 0 is not this program's memory: write must fail with -EFAULT. */
	mov	x0, #0
	mov	x1, #16
	sys	SYS_WRITE
	cmn	x0, #SYS_EFAULT
	b.ne	1f
	print	efault_msg, efault_len
1:
	/* No system call 99: must fail with -ENOSYS. */
	sys	99
	cmn	x0, #SYS_ENOSYS
	b.ne	2f
	print	enosys_msg, enosys_len
2:
	/* The stack is writable: store and read back through it. */
	mov	x2, #0x5a
	str	x2, [sp, #-16]!
	ldr	x3, [sp], #16
	cmp	x2, x3
	b.ne	3f
	print	stack_msg, stack_len
3:
	/* Terminal control bytes (ESC, BEL) must reach the console as '?'. */
	print	escape_msg, escape_len
	mov	x0, #7
	sys	SYS_EXIT
	brk	#0

hello_msg:	.ascii "[user] hello from EL0\n"
	.equ	hello_len, . - hello_msg
efault_msg:	.ascii "[user] bad pointer refused\n"
	.equ	efault_len, . - efault_msg
enosys_msg:	.ascii "[user] unknown call refused\n"
	.equ	enosys_len, . - enosys_msg
stack_msg:	.ascii "[user] stack works\n"
	.equ	stack_len, . - stack_msg
escape_msg:	.ascii "[user] control bytes \033[2J\007 filtered\n"
	.equ	escape_len, . - escape_msg
	.balign 4
user_hello_end:

/* Writes over its own read-only code: must be killed, with the kernel still running. */
	.global user_bad_start, user_bad_end
user_bad_start:
	print	bad_msg, bad_len
	adr	x1, user_bad_start
	str	xzr, [x1]
	print	alive_msg, alive_len
	mov	x0, #0
	sys	SYS_EXIT

bad_msg:	.ascii "[user] writing to my own code\n"
	.equ	bad_len, . - bad_msg
alive_msg:	.ascii "[user] write to code was allowed\n"
	.equ	alive_len, . - alive_msg
	.balign 4
user_bad_end:

/*
 * Twins: two copies run at the same addresses in different address spaces. Each keeps
 * its argument in its own stack page across several switches, then exits with what it
 * reads back. Shared memory would make one twin return the other's value.
 */
	.global user_twin_start, user_twin_end
user_twin_start:
	mov	x19, x0
	str	x0, [sp, #-16]!
	mov	x20, #5
1:	sys	SYS_YIELD
	subs	x20, x20, #1
	b.ne	1b
	ldr	x21, [sp], #16
	cmp	x21, x19
	b.ne	2f
	print	twin_msg, twin_len
2:	mov	x0, x21
	sys	SYS_EXIT
	brk	#0

twin_msg:	.ascii "[user] twin kept its own memory\n"
	.equ	twin_len, . - twin_msg
	.balign 4
user_twin_end:

/*
 * Started holding only PERM_CONSOLE (plus an unknown bit the kernel must ignore). Gives
 * console access up, then must be refused printing and unable to get it back. Exits 9
 * if every check passed, else the number of the check that failed.
 */
	.global user_perm_start, user_perm_end
user_perm_start:
	sys	SYS_PERM_GET
	cmp	x0, #PERM_CONSOLE
	b.ne	1f
	print	perm_msg, perm_len

	mov	x0, #PERM_CONSOLE
	sys	SYS_PERM_DROP
	cbnz	x0, 2f

	print	perm_fail_msg, perm_fail_len
	cmn	x0, #SYS_EPERM
	b.ne	3f

	/* Dropping nothing or everything must not bring any permission back. */
	mov	x0, #0
	sys	SYS_PERM_DROP
	cbnz	x0, 4f
	mov	x0, #-1
	sys	SYS_PERM_DROP
	cbnz	x0, 4f
	sys	SYS_PERM_GET
	cbnz	x0, 4f

	mov	x0, #9
	sys	SYS_EXIT
1:	mov	x0, #1
	sys	SYS_EXIT
2:	mov	x0, #2
	sys	SYS_EXIT
3:	mov	x0, #3
	sys	SYS_EXIT
4:	mov	x0, #4
	sys	SYS_EXIT
	brk	#0

perm_msg:	.ascii "[user] holding the console permission only\n"
	.equ	perm_len, . - perm_msg
perm_fail_msg:	.ascii "[user] printed after giving up the console\n"
	.equ	perm_fail_len, . - perm_fail_msg
	.balign 4
user_perm_end:

/*
 * Message passing. The server answers arg requests: each reply goes back to the
 * sender the kernel named and carries the first word plus one and the second word
 * unchanged. It also checks that a send to itself and to pid 0 are refused, then
 * exits with the number of requests answered (else 100 + the failed check).
 */
	.global user_server_start, user_server_end
user_server_start:
	mov	x19, x0
	mov	x20, #0
1:	cmp	x20, x19
	b.eq	2f
	sys	SYS_RECV
	add	x1, x1, #1
	sys	SYS_SEND
	cbnz	x0, 8f
	add	x20, x20, #1
	b	1b
2:	sys	SYS_GETPID
	sys	SYS_SEND
	cmn	x0, #SYS_EDEADLK
	b.ne	9f
	mov	x0, #0
	sys	SYS_SEND
	cmn	x0, #SYS_ESRCH
	b.ne	9f
	print	server_msg, server_len
	mov	x0, x20
	sys	SYS_EXIT
8:	mov	x0, #101
	sys	SYS_EXIT
9:	mov	x0, #102
	sys	SYS_EXIT
	brk	#0

server_msg:	.ascii "[user] server answered every request\n"
	.equ	server_len, . - server_msg
	.balign 4
user_server_end:

/*
 * Client: sends three requests (i, own pid) to the server whose pid is arg, and checks
 * each reply comes from the server and carries (i + 1, own pid), so replies never go
 * to the wrong client. Exits 5, else the number of the failed check.
 */
	.global user_client_start, user_client_end
user_client_start:
	mov	x19, x0
	sys	SYS_GETPID
	mov	x21, x0
	mov	x20, #1
1:	mov	x0, x19
	mov	x1, x20
	mov	x2, x21
	sys	SYS_SEND
	cbnz	x0, 7f
	sys	SYS_RECV
	cmp	x0, x19
	b.ne	8f
	add	x3, x20, #1
	cmp	x1, x3
	b.ne	9f
	cmp	x2, x21
	b.ne	9f
	add	x20, x20, #1
	cmp	x20, #3
	b.ls	1b
	print	client_msg, client_len
	mov	x0, #5
	sys	SYS_EXIT
7:	mov	x0, #1
	sys	SYS_EXIT
8:	mov	x0, #2
	sys	SYS_EXIT
9:	mov	x0, #3
	sys	SYS_EXIT
	brk	#0

client_msg:	.ascii "[user] client got every reply\n"
	.equ	client_len, . - client_msg
	.balign 4
user_client_end:

/* Yields a few times without ever receiving, then exits 0. */
	.global user_quitter_start, user_quitter_end
user_quitter_start:
	mov	x19, #5
1:	sys	SYS_YIELD
	subs	x19, x19, #1
	b.ne	1b
	mov	x0, #0
	sys	SYS_EXIT
	brk	#0
	.balign 4
user_quitter_end:

/* Sends to the quitter (pid in arg), which never receives: must fail, exit 6. */
	.global user_lonely_start, user_lonely_end
user_lonely_start:
	mov	x1, #1
	mov	x2, #2
	sys	SYS_SEND
	cmn	x0, #SYS_ESRCH
	b.ne	1f
	print	lonely_msg, lonely_len
	mov	x0, #6
	sys	SYS_EXIT
1:	mov	x0, #1
	sys	SYS_EXIT
	brk	#0

lonely_msg:	.ascii "[user] send to an ended program failed\n"
	.equ	lonely_len, . - lonely_msg
	.balign 4
user_lonely_end:

/*
 * The key store through system calls. Makes a key, seals 32 bytes in a stack buffer and
 * checks they changed, opens them and checks they came back; a changed sealed message,
 * another handle, a read-only buffer and an over-long one must be refused; a destroyed
 * key must be refused; and one program may hold only SYS_KEY_PER_PROGRAM keys. It ends
 * holding keys, which the kernel must wipe. Exits 8, or 100 + the failed check. Without
 * a strong random generator (no keys yet), it says so and exits 8.
 */
	.equ	VAULT_LEN, 32
	.global user_vault_start, user_vault_end
user_vault_start:
	mov	x24, #1
	sys	SYS_KEY_NEW
	cmn	x0, #SYS_EAGAIN
	b.ne	1f
	print	vault_weak_msg, vault_weak_len
	mov	x0, #8
	sys	SYS_EXIT
1:	cmp	x0, #0
	b.le	vault_fail
	mov	x19, x0
	mov	x24, #2
	sys	SYS_KEY_NEW
	cmp	x0, #0
	b.le	vault_fail
	sub	sp, sp, #128
	mov	x20, sp

	/* The data goes after the room for the nonce. */
	adr	x1, vault_data
	add	x2, x20, #SYS_KEY_DATA_OFFSET
	mov	x3, #VAULT_LEN
2:	ldrb	w4, [x1], #1
	strb	w4, [x2], #1
	subs	x3, x3, #1
	b.ne	2b

	mov	x24, #3
	mov	x0, x19
	mov	x1, x20
	mov	x2, #VAULT_LEN
	sys	SYS_KEY_SEAL
	cbnz	x0, vault_fail
	mov	x24, #4
	bl	vault_compare
	cbz	x5, vault_fail		/* sealed data must differ from the data */
	mov	x24, #5
	mov	x0, x19
	mov	x1, x20
	mov	x2, #(VAULT_LEN + SYS_KEY_OVERHEAD)
	sys	SYS_KEY_OPEN
	cmp	x0, #VAULT_LEN
	b.ne	vault_fail
	mov	x24, #6
	bl	vault_compare
	cbnz	x5, vault_fail		/* opened data must equal the data */
	print	vault_ok_msg, vault_ok_len

	/* Sealed again, one byte changed: refused. */
	mov	x24, #7
	mov	x0, x19
	mov	x1, x20
	mov	x2, #VAULT_LEN
	sys	SYS_KEY_SEAL
	cbnz	x0, vault_fail
	ldrb	w4, [x20, #20]
	eor	w4, w4, #1
	strb	w4, [x20, #20]
	mov	x24, #8
	mov	x0, x19
	mov	x1, x20
	mov	x2, #(VAULT_LEN + SYS_KEY_OVERHEAD)
	sys	SYS_KEY_OPEN
	cmn	x0, #SYS_EBADMSG
	b.ne	vault_fail
	print	vault_changed_msg, vault_changed_len

	/* Another handle (same slot, other generation), read-only and over-long buffers. */
	mov	x24, #9
	add	x0, x19, #0x100
	mov	x1, x20
	mov	x2, #(VAULT_LEN + SYS_KEY_OVERHEAD)
	sys	SYS_KEY_OPEN
	cmn	x0, #SYS_EBADF
	b.ne	vault_fail
	mov	x24, #10
	mov	x0, x19
	adr	x1, user_vault_start
	mov	x2, #VAULT_LEN
	sys	SYS_KEY_SEAL
	cmn	x0, #SYS_EFAULT
	b.ne	vault_fail
	mov	x24, #11
	mov	x0, x19
	mov	x1, x20
	mov	x2, #(SYS_KEY_MAX_DATA + 1)
	sys	SYS_KEY_SEAL
	cmn	x0, #SYS_E2BIG
	b.ne	vault_fail
	print	vault_refused_msg, vault_refused_len

	/* Destroyed: the handle is dead. */
	mov	x24, #12
	mov	x0, x19
	sys	SYS_KEY_DESTROY
	cbnz	x0, vault_fail
	mov	x24, #13
	mov	x0, x19
	mov	x1, x20
	mov	x2, #VAULT_LEN
	sys	SYS_KEY_SEAL
	cmn	x0, #SYS_EBADF
	b.ne	vault_fail
	print	vault_destroyed_msg, vault_destroyed_len

	/* Holding one key, SYS_KEY_PER_PROGRAM - 1 more are allowed, then -ENOSPC. */
	mov	x24, #14
	mov	x23, #0
3:	sys	SYS_KEY_NEW
	cmp	x0, #0
	b.le	4f
	add	x23, x23, #1
	cmp	x23, #20
	b.lo	3b
4:	cmn	x0, #SYS_ENOSPC
	b.ne	vault_fail
	cmp	x23, #(SYS_KEY_PER_PROGRAM - 1)
	b.ne	vault_fail
	print	vault_limit_msg, vault_limit_len
	add	sp, sp, #128
	mov	x0, #8
	sys	SYS_EXIT

/* x5 = how many of the VAULT_LEN bytes at x20 + 12 differ from vault_data. */
vault_compare:
	adr	x1, vault_data
	add	x2, x20, #SYS_KEY_DATA_OFFSET
	mov	x3, #VAULT_LEN
	mov	x5, #0
1:	ldrb	w4, [x1], #1
	ldrb	w6, [x2], #1
	cmp	w4, w6
	cinc	x5, x5, ne
	subs	x3, x3, #1
	b.ne	1b
	ret

vault_fail:
	add	x0, x24, #100
	sys	SYS_EXIT
	brk	#0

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
	.balign 4
user_vault_end:

/*
 * Files: opens HELLO.TXT (asked for in lower case), reads it in 40-byte pieces and
 * checks how it starts, checks that bad calls are refused and the open-file limit
 * holds, lists the root directory, then drops the files permission: opening, listing,
 * and reading a file still open, must be refused. Exits with the number of bytes read, or 1000 plus the failing step.
 */
	.global user_files_start, user_files_end
user_files_start:
	sub	sp, sp, #128
	mov	x20, sp
	mov	x24, #1
	adr	x0, files_name
	mov	x1, #files_name_len
	sys	SYS_OPEN
	cmp	x0, #0
	b.lt	files_fail
	mov	x19, x0
	mov	x21, #0
1:	mov	x24, #2
	mov	x0, x19
	add	x1, x20, #64
	mov	x2, #40
	sys	SYS_READ
	cmp	x0, #0
	b.lt	files_fail
	b.eq	3f
	cbnz	x21, 2f
	mov	x24, #3			/* the first piece: how the file starts */
	adr	x1, files_head
	add	x2, x20, #64
	mov	x3, #files_head_len
4:	ldrb	w4, [x1], #1
	ldrb	w5, [x2], #1
	cmp	w4, w5
	b.ne	files_fail
	subs	x3, x3, #1
	b.ne	4b
2:	add	x21, x21, x0
	b	1b
3:	print	files_read_msg, files_read_len

	mov	x24, #4			/* into read-only memory (its code) */
	mov	x0, x19
	adr	x1, user_files_start
	mov	x2, #8
	sys	SYS_READ
	cmn	x0, #SYS_EFAULT
	b.ne	files_fail
	mov	x24, #5			/* a descriptor never opened */
	mov	x0, #7
	mov	x1, x20
	mov	x2, #8
	sys	SYS_READ
	cmn	x0, #SYS_EBADF
	b.ne	files_fail
	mov	x24, #6
	adr	x0, files_missing
	mov	x1, #files_missing_len
	sys	SYS_OPEN
	cmn	x0, #SYS_ENOENT
	b.ne	files_fail
	mov	x24, #7
	adr	x0, files_missing
	mov	x1, #(SYS_NAME_MAX + 1)
	sys	SYS_OPEN
	cmn	x0, #SYS_ENAMETOOLONG
	b.ne	files_fail
	mov	x24, #8			/* a name outside its memory */
	mov	x0, #0
	mov	x1, #9
	sys	SYS_OPEN
	cmn	x0, #SYS_EFAULT
	b.ne	files_fail
	mov	x24, #9
	mov	x0, x19
	sys	SYS_CLOSE
	cbnz	x0, files_fail
	mov	x24, #10
	mov	x0, x19
	sys	SYS_CLOSE
	cmn	x0, #SYS_EBADF
	b.ne	files_fail
	print	files_bad_msg, files_bad_len

	/* Listing: HELLO.TXT is among at least three entries. */
	mov	x22, #0
	mov	x23, #0
6:	mov	x24, #15
	mov	x0, x22
	add	x1, x20, #64
	mov	x2, #SYS_LIST_MAX
	sys	SYS_LIST
	cmp	x0, #0
	b.lt	files_fail
	b.eq	8f
	add	x22, x22, #1
	cmp	x0, #files_hello_len
	b.ne	6b
	adr	x1, files_hello
	add	x2, x20, #64
	mov	x3, #files_hello_len
7:	ldrb	w4, [x1], #1
	ldrb	w5, [x2], #1
	cmp	w4, w5
	b.ne	6b
	subs	x3, x3, #1
	b.ne	7b
	mov	x23, #1
	b	6b
8:	mov	x24, #16
	cbz	x23, files_fail
	cmp	x22, #3
	b.lo	files_fail
	mov	x24, #17		/* a buffer too small for the name */
	mov	x0, #0
	add	x1, x20, #64
	mov	x2, #2
	sys	SYS_LIST
	cmn	x0, #SYS_E2BIG
	b.ne	files_fail
	mov	x24, #18		/* into read-only memory */
	mov	x0, #0
	adr	x1, user_files_start
	mov	x2, #SYS_LIST_MAX
	sys	SYS_LIST
	cmn	x0, #SYS_EFAULT
	b.ne	files_fail
	print	files_list_msg, files_list_len

	mov	x22, #SYS_FILES_PER_PROGRAM
5:	mov	x24, #11
	adr	x0, files_name
	mov	x1, #files_name_len
	sys	SYS_OPEN
	cmp	x0, #0
	b.lt	files_fail
	mov	x19, x0
	subs	x22, x22, #1
	b.ne	5b
	mov	x24, #12
	adr	x0, files_name
	mov	x1, #files_name_len
	sys	SYS_OPEN
	cmn	x0, #SYS_EMFILE
	b.ne	files_fail
	print	files_limit_msg, files_limit_len

	mov	x0, #PERM_FILES
	sys	SYS_PERM_DROP
	mov	x24, #13
	adr	x0, files_name
	mov	x1, #files_name_len
	sys	SYS_OPEN
	cmn	x0, #SYS_EPERM
	b.ne	files_fail
	mov	x24, #14
	mov	x0, x19
	mov	x1, x20
	mov	x2, #8
	sys	SYS_READ
	cmn	x0, #SYS_EPERM
	b.ne	files_fail
	mov	x24, #19
	mov	x0, #0
	add	x1, x20, #64
	mov	x2, #SYS_LIST_MAX
	sys	SYS_LIST
	cmn	x0, #SYS_EPERM
	b.ne	files_fail
	print	files_dropped_msg, files_dropped_len
	mov	x0, x21
	sys	SYS_EXIT
files_fail:
	add	x0, x24, #1000
	sys	SYS_EXIT
	brk	#0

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
	.balign 4
user_files_end:

/* Reads a register only the kernel may use: must be killed. */
	.global user_priv_start, user_priv_end
user_priv_start:
	mrs	x1, sctlr_el1
	mov	x0, #0
	sys	SYS_EXIT
	brk	#0
	.balign 4
user_priv_end:

/* Tries to read kernel memory (the kernel image): must be killed. */
	.global user_peek_start, user_peek_end
user_peek_start:
	ldr	x1, peek_addr
	ldr	x2, [x1]
	mov	x0, #0
	sys	SYS_EXIT
	.balign 8
	.global user_peek_addr_offset
peek_addr:	.quad 0
user_peek_end:
	.equ	user_peek_addr_offset, peek_addr - user_peek_start

#endif
