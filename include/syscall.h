/*
 * Project: OS-001
 * Date: 2026-11-26
 * Authors: kwan, oda, sokpheng001
 *
 * System call numbers and error codes, shared by the kernel and user programs (safe
 * to include from assembly). AArch64 convention: number in x8, arguments in x0-x5,
 * `svc #0`, result in x0 (negative = error).
 */

#ifndef OS001_SYSCALL_H
#define OS001_SYSCALL_H

/*
 * write(buf, len): print len bytes of the caller's memory on the console; returns len.
 * Needs PERM_CONSOLE.
 */
#define SYS_WRITE     0
/* exit(code): end the calling program. Does not return. */
#define SYS_EXIT      1
/* yield(): let other threads run. Returns 0. */
#define SYS_YIELD     2
/* perm_get(): the caller's permission set (perm.h). */
#define SYS_PERM_GET  3
/* perm_drop(set): give up the permissions in set for good; returns what is left. */
#define SYS_PERM_DROP 4
/*
 * send(pid, w0, w1): send a two-word message to program pid and wait until it is
 * received; returns 0 (ipc.h).
 */
#define SYS_SEND      5
/* recv(): wait for a message; returns the sender's pid in x0 and the words in x1-x2. */
#define SYS_RECV      6
/* getpid(): the caller's own id (above 0, never reused). */
#define SYS_GETPID    7

/*
 * The kernel's key store (keys.h): keys stay in the kernel; a program holds handles.
 * key_new(): a new 256-bit key for the caller; returns its handle (above 0), or
 * -EAGAIN while the random generator is not strong, -ENOSPC when the caller holds
 * SYS_KEY_PER_PROGRAM keys or the store is full. Keys are wiped when the program ends.
 */
#define SYS_KEY_NEW	8
/*
 * key_seal(handle, buf, len): seal (ChaCha20-Poly1305) the len bytes at buf +
 * SYS_KEY_DATA_OFFSET in place: buf then holds the nonce, the ciphertext and the tag,
 * len + SYS_KEY_OVERHEAD bytes. buf must be writable memory of the caller (its stack).
 * Returns 0, or -EBADF (not the caller's key), -E2BIG (len over SYS_KEY_MAX_DATA).
 */
#define SYS_KEY_SEAL	9
/*
 * key_open(handle, buf, len): open the sealed message of len bytes at buf in place;
 * returns the data's length (len - SYS_KEY_OVERHEAD), the data at buf +
 * SYS_KEY_DATA_OFFSET. A damaged or changed message: -EBADMSG, buf unchanged.
 */
#define SYS_KEY_OPEN	10
/* key_destroy(handle): wipe and free one of the caller's keys; returns 0 or -EBADF. */
#define SYS_KEY_DESTROY 11

/*
 * open(name, len): open the file name (len bytes, an 8.3 name such as "HELLO.TXT", no
 * NUL) on the boot volume for reading. Returns a file descriptor (0 or more), or
 * -ENOENT (no such file or a bad name), -EISDIR, -EMFILE (SYS_FILES_PER_PROGRAM open),
 * -ENAMETOOLONG, -EFAULT. Needs PERM_FILES.
 */
#define SYS_OPEN  12
/*
 * read(fd, buf, len): read up to len bytes of open file fd into buf (writable memory of
 * the caller: its stack) and move on past them; returns the number read, 0 at the end.
 * Needs PERM_FILES (held now, not only when the file was opened).
 */
#define SYS_READ  13
/* close(fd): close open file fd; returns 0 or -EBADF. Needs no permission. */
#define SYS_CLOSE 14

/*
 * list(index, buf, len): the name of the index-th entry (0 first) of the boot volume's
 * root directory, such as "HELLO.TXT", or "DOCS/" for a directory, into buf (writable
 * memory of the caller: its stack), without a NUL. Returns the name's length, 0 past
 * the last entry, or -E2BIG (len too small: SYS_LIST_MAX always fits), -EFAULT, -EIO.
 * Needs PERM_FILES.
 */
#define SYS_LIST     15
#define SYS_LIST_MAX 13 /* a directory's name and its '/' */

#define SYS_FILES_PER_PROGRAM 8	 /* open files one program may hold at once */
#define SYS_NAME_MAX	      12 /* longest file name: "NAMEXXXX.EXT" */

#define SYS_KEY_DATA_OFFSET 12	 /* the nonce comes first */
#define SYS_KEY_OVERHEAD    28	 /* nonce and tag */
#define SYS_KEY_MAX_DATA    1024 /* most bytes one call seals */
#define SYS_KEY_PER_PROGRAM 8	 /* keys one program may hold at once */

/* Errors, returned negated. */
#define SYS_EPERM	 1  /* the caller does not hold the permission */
#define SYS_ENOENT	 2  /* no such file */
#define SYS_ESRCH	 3  /* no such program, or it ended */
#define SYS_EIO		 5  /* the disk failed, or the file is damaged */
#define SYS_E2BIG	 7  /* data too long */
#define SYS_EBADF	 9  /* no such key handle or open file, or not the caller's */
#define SYS_EAGAIN	 11 /* not possible yet (no strong random numbers) */
#define SYS_ENOMEM	 12 /* the kernel is out of memory */
#define SYS_EFAULT	 14 /* a pointer outside the caller's own memory */
#define SYS_EISDIR	 21 /* a directory where a file is needed */
#define SYS_EMFILE	 24 /* the caller has too many open files */
#define SYS_ENOSPC	 28 /* no room for another key */
#define SYS_EDEADLK	 35 /* a message to itself: it could never be received */
#define SYS_ENAMETOOLONG 36 /* a file name longer than SYS_NAME_MAX */
#define SYS_ENOSYS	 38 /* no such system call */
#define SYS_EBADMSG	 74 /* a sealed message that is damaged or changed */

#endif /* OS001_SYSCALL_H */
