/*
 * Project: Wyrm OS
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * Program loading: a file is read whole into a kernel buffer and handed to user_spawn,
 * which copies it into the new program's own pages. The buffer is freed before the
 * program runs, so a program never shares memory with the kernel.
 */

#include "exec.h"
#include "heap.h"

struct user_proc *exec_file(struct fat32 *fs, const char *name, u64 arg, u32 perms)
{
	struct fat32_file f;

	if (fat32_find(fs, name, &f) != 0 || f.directory || f.size == 0 || f.size > EXEC_MAX_SIZE)
		return NULL;

	u8 *code = kmalloc(f.size);
	struct user_proc *p = NULL;

	if (code && fat32_read(fs, &f, 0, code, f.size) == (long)f.size)
		p = user_spawn(name, code, f.size, arg, perms);
	kfree(code);
	return p;
}
