/*
 * Project: OS-001
 * Date: 2026-12-17
 * Authors: kwan, oda, sokpheng001
 *
 * Files for programs: each program has a small table of open files on the volume the
 * kernel booted from. The system calls in kernel/user.c check permissions and copy
 * to and from the program's memory; this module works on kernel buffers only.
 */

#ifndef OS001_FILE_H
#define OS001_FILE_H

#include "fs/fat32.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Open files one program may hold at once. */
#define FILE_MAX_OPEN 8u

/* One slot of a program's table. */
struct file_slot {
	bool open;
	struct fat32_file f;
	u32 pos; /* where the next read starts */
};

/* The volume programs' files live on, or NULL if there is none. */
void file_set_volume(struct fat32 *fs);

/*
 * Open the file name (an 8.3 name, NUL-terminated) for reading into a free slot of
 * table. Returns the slot number (the file descriptor), or a negated SYS_E* error:
 * ENOENT (no volume, no such file, or a bad name), EISDIR, EMFILE (table full), EIO.
 */
long file_open(struct file_slot table[FILE_MAX_OPEN], const char *name);

/*
 * Read up to len bytes from descriptor fd into buf (kernel memory) and move on past
 * them. Returns the number read (0 at the end), or -SYS_EBADF or -SYS_EIO.
 */
long file_read(struct file_slot table[FILE_MAX_OPEN], u64 fd, void *buf, u32 len);

/*
 * The index-th entry of the volume's root directory: its name ("HELLO.TXT", printable
 * ASCII only) and whether it is a directory. Returns the name's length, 0 past the last
 * entry (or with no volume), or -SYS_EIO.
 */
long file_list(u32 index, char name[FAT32_NAME_SIZE], bool *directory);

/* Close descriptor fd. Returns 0 or -SYS_EBADF. */
long file_close(struct file_slot table[FILE_MAX_OPEN], u64 fd);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_FILE_H */
