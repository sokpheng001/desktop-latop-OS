/*
 * Project: Wyrm OS
 * Date: 2026-12-17
 * Authors: kwan, oda, sokpheng001
 *
 * Open files of programs (include/file.h). The volume is shared by every program and
 * the FAT32 code keeps one sector buffer per volume, so each call into it runs with
 * IRQs masked: no other thread can enter between. Every block driver here polls, so
 * nothing needs an interrupt to finish meanwhile.
 */

#include "file.h"
#include "arch.h"
#include "lib/string.h"
#include "syscall.h"

static struct fat32 *file_volume;

void file_set_volume(struct fat32 *fs)
{
	file_volume = fs;
}

long file_open(struct file_slot table[FILE_MAX_OPEN], const char *name)
{
	struct fat32_file f;
	u32 fd = 0;

	while (fd < FILE_MAX_OPEN && table[fd].open)
		fd++;
	if (fd == FILE_MAX_OPEN)
		return -SYS_EMFILE;
	if (!file_volume)
		return -SYS_ENOENT;

	unsigned long flags = arch_irq_save();
	int rc = fat32_find(file_volume, name, &f);

	arch_irq_restore(flags);
	if (rc != 0)
		return -SYS_ENOENT;
	if (f.directory)
		return -SYS_EISDIR;
	table[fd].f = f;
	table[fd].pos = 0;
	table[fd].open = true;
	return (long)fd;
}

/* The open slot fd names, or NULL. */
static struct file_slot *slot(struct file_slot table[FILE_MAX_OPEN], u64 fd)
{
	return fd < FILE_MAX_OPEN && table[fd].open ? &table[fd] : NULL;
}

long file_read(struct file_slot table[FILE_MAX_OPEN], u64 fd, void *buf, u32 len)
{
	struct file_slot *s = slot(table, fd);

	if (!s)
		return -SYS_EBADF;
	if (!file_volume)
		return -SYS_EIO;

	unsigned long flags = arch_irq_save();
	long n = fat32_read(file_volume, &s->f, s->pos, buf, len);

	arch_irq_restore(flags);
	if (n < 0)
		return -SYS_EIO;
	s->pos += (u32)n;
	return n;
}

long file_close(struct file_slot table[FILE_MAX_OPEN], u64 fd)
{
	struct file_slot *s = slot(table, fd);

	if (!s)
		return -SYS_EBADF;
	s->open = false;
	return 0;
}

long file_list(u32 index, char name[FAT32_NAME_SIZE], bool *directory)
{
	struct fat32_file f;

	if (!file_volume)
		return 0;

	unsigned long flags = arch_irq_save();
	int rc = fat32_readdir(file_volume, index, name, &f);

	arch_irq_restore(flags);
	if (rc < 0)
		return -SYS_EIO;
	if (rc > 0)
		return 0;
	*directory = f.directory;
	return (long)strlen(name);
}
