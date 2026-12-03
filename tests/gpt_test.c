/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the GPT reader (kernel/gpt.c) on an image made by tools/mkdisk.c: the
 * partition must be found and mounted through FAT32, it must not reach outside itself,
 * a damaged primary table must fall back to the backup, and hostile tables (correct
 * checksums around bad values) must be rejected as a whole.
 */

#include "fs/fat32.h"
#include "gpt.h"
#include "lib/crc32.h"
#include "lib/string.h"

/* The few host libc/POSIX functions used, declared by hand so no host headers clash with ours. */
int printf(const char *fmt, ...);
void *malloc(unsigned long n);
int open(const char *path, int flags, ...);
long read(int fd, void *buf, unsigned long n);
int close(int fd);

#define HOST_O_RDONLY 0
#define SECTOR	      512u
#define IMAGE_MAX     (48u * 1024u * 1024u)

static unsigned char *image, *pristine;
static usize image_size;
static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("gpt_test: FAILED: %s\n", what);
		failures++;
	}
}

static bool same(const void *a, const void *b, usize n)
{
	const unsigned char *x = a, *y = b;

	for (usize i = 0; i < n; i++)
		if (x[i] != y[i])
			return false;
	return true;
}

static bool str_equal(const char *a, const char *b)
{
	return strlen(a) == strlen(b) && same(a, b, strlen(a));
}

static int disk_read(void *ctx, u64 sector, void *buf, u32 count)
{
	(void)ctx;
	memcpy(buf, image + sector * SECTOR, (usize)count * SECTOR);
	return 0;
}

static int disk_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1;
}

static struct block_dev disk = {.name = "test",
				.sector_size = SECTOR,
				.read_only = true,
				.read = disk_read,
				.write = disk_write};

static u32 get32(const unsigned char *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put32(unsigned char *p, u32 v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static void put64(unsigned char *p, u64 v)
{
	put32(p, (u32)v);
	put32(p + 4, (u32)(v >> 32));
}

static u64 get64(const unsigned char *p)
{
	return (u64)get32(p) | (u64)get32(p + 4) << 32;
}

static unsigned char *header(int backup)
{
	return image + (backup ? disk.sectors - 1 : 1) * SECTOR;
}

static unsigned char *entries(int backup)
{
	return image + get64(header(backup) + 72) * SECTOR;
}

/* Recompute both CRCs of one table, as a hostile disk maker would. */
static void resign(int backup)
{
	unsigned char *h = header(backup);
	u32 n = get32(h + 80) > 128 ? 128 : get32(h + 80);

	put32(h + 88, crc32(entries(backup), (usize)n * 128));
	put32(h + 16, 0);
	put32(h + 16, crc32(h, get32(h + 12) > SECTOR ? 92 : get32(h + 12)));
}

static void restore(void)
{
	memcpy(image, pristine, image_size);
}

static int scan(bool *backup)
{
	struct gpt_part parts[GPT_MAX_PARTS];

	return gpt_scan(&disk, parts, GPT_MAX_PARTS, backup);
}

/* Change both tables with edit, re-sign them, and expect the disk to be rejected. */
static void hostile(void (*edit)(int backup), const char *what)
{
	bool backup;

	restore();
	edit(0);
	edit(1);
	resign(0);
	resign(1);
	check(scan(&backup) == -1, what);
}

static void edit_past_usable(int b)
{
	put64(entries(b) + 40, get64(header(b) + 48) + 1);
}

static void edit_many_entries(int b)
{
	put32(header(b) + 80, 0xffffffffu);
}

static void edit_overlap(int b)
{
	/* A second partition starting inside the first. */
	memcpy(entries(b) + 128, entries(b), 128);
	put64(entries(b) + 128 + 32, get64(entries(b) + 32) + 10);
}

static void edit_entries_in_usable(int b)
{
	put64(header(b) + 72, get64(header(b) + 40) + 8);
}

static void edit_header_size(int b)
{
	put32(header(b) + 12, 1000);
}

static void edit_entry_size(int b)
{
	put32(header(b) + 84, 64);
}

static void edit_first_after_last(int b)
{
	put64(entries(b) + 32, get64(entries(b) + 40) + 1);
}

static void test_valid(void)
{
	struct gpt_part parts[GPT_MAX_PARTS];
	bool backup;
	int n = gpt_scan(&disk, parts, GPT_MAX_PARTS, &backup);

	check(n == 1 && !backup, "the valid table is not read from the primary copy");
	if (n != 1)
		return;
	check(parts[0].first == 2048 && str_equal(parts[0].name, "testp1") &&
		  parts[0].blk.sectors == disk.sectors - 2048 - 33 && parts[0].blk.read_only,
	      "wrong partition position, size, name or write permission");

	/* Sector 0 of the partition is disk sector 2048; its end is the partition's. */
	unsigned char a[SECTOR], b[SECTOR * 2];

	check(block_read(&parts[0].blk, 0, a, 1) == 0 && same(a, image + 2048 * SECTOR, SECTOR),
	      "partition sector 0 is not the partition's first disk sector");
	check(block_read(&parts[0].blk, parts[0].blk.sectors, a, 1) < 0 &&
		  block_read(&parts[0].blk, parts[0].blk.sectors - 1, b, 2) < 0 &&
		  block_write(&parts[0].blk, 0, a, 1) < 0,
	      "a read past the partition or a write was allowed");

	struct fat32 fs;
	struct fat32_file f;

	check(fat32_mount(&fs, &parts[0].blk) == 0 && str_equal(fs.label, "OS-001 BOOT") &&
		  fat32_find(&fs, "HELLO.TXT", &f) == 0,
	      "the FAT32 volume in the partition cannot be mounted or read");

	/* With room for none, the partition is checked but not returned. */
	check(gpt_scan(&disk, parts, 0, &backup) == 0, "max 0 does not return 0 partitions");
}

static void test_damage(void)
{
	bool backup;

	restore();
	header(0)[20] ^= 1;
	check(scan(&backup) == 1 && backup, "damaged primary header: backup not used");
	header(1)[20] ^= 1;
	check(scan(&backup) == -1, "both headers damaged: not rejected");

	restore();
	entries(0)[60] ^= 1;
	check(scan(&backup) == 1 && backup, "damaged primary entries: backup not used");
	entries(1)[60] ^= 1;
	check(scan(&backup) == -1, "both entry arrays damaged: not rejected");

	restore();
	put64(header(0) + 24, 5); /* MyLBA must be where the header is */
	resign(0);
	check(scan(&backup) == 1 && backup, "header at the wrong LBA: backup not used");

	restore();
	memset(image, 0, image_size);
	check(scan(&backup) == -1, "a blank disk is not rejected");

	restore();
	disk.sector_size = 4096;
	check(scan(&backup) == -1, "a disk with 4096-byte sectors is not rejected");
	disk.sector_size = SECTOR;
}

int main(int argc, char **argv)
{
	int fd = argc == 2 ? open(argv[1], HOST_O_RDONLY) : -1;
	long n;

	image = malloc(IMAGE_MAX);
	pristine = malloc(IMAGE_MAX);
	if (fd < 0 || !image || !pristine) {
		printf("usage: gpt_test IMAGE\n");
		return 2;
	}
	while (image_size < IMAGE_MAX &&
	       (n = read(fd, pristine + image_size, IMAGE_MAX - image_size)) > 0)
		image_size += (usize)n;
	close(fd);
	if (image_size == 0 || image_size % SECTOR != 0 || image_size == IMAGE_MAX) {
		printf("gpt_test: cannot read %s\n", argv[1]);
		return 2;
	}
	disk.sectors = image_size / SECTOR;

	restore();
	test_valid();
	test_damage();
	hostile(edit_past_usable, "a partition past the usable area");
	hostile(edit_many_entries, "4 billion entries");
	hostile(edit_overlap, "overlapping partitions");
	hostile(edit_entries_in_usable, "an entry array inside the usable area");
	hostile(edit_header_size, "a header larger than a sector");
	hostile(edit_entry_size, "64-byte entries");
	hostile(edit_first_after_last, "a partition ending before it starts");

	if (failures) {
		printf("gpt_test: %d failure(s)\n", failures);
		return 1;
	}
	printf("gpt_test: all passed\n");
	return 0;
}
