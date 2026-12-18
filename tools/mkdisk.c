/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Host tool: build a bootable UEFI disk image (PC or 64-bit ARM). The disk has a GUID
 * Partition Table with one partition, the EFI system partition, formatted FAT32 and
 * holding the given files in folders, so UEFI firmware boots the loader at the
 * removable-media path (\EFI\BOOT\BOOTX64.EFI or BOOTAA64.EFI) from it. Written from the
 * UEFI Specification 2.10, chapter 5 ("GUID Partition Table (GPT) Disk Layout"), and
 * Microsoft's "FAT32 File System Specification" (version 1.03, 2000).
 *
 * Usage: mkdisk IMAGE SIZE_MIB DEST=SOURCE...
 * DEST is the path inside the partition (folders separated by '/'), each part a valid
 * upper-case 8.3 name; SOURCE is the host file to copy there. The image is the same
 * for the same inputs (fixed GUIDs, serial number and dates), so builds are
 * reproducible.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR_SIZE 512u
#define MIB_SECTORS (1024u * 1024u / SECTOR_SIZE)

/* GPT (UEFI 2.10, 5.3): 128 entries of 128 bytes, 32 sectors, after the header. */
#define GPT_ENTRIES	    128u
#define GPT_ENTRY_SIZE	    128u
#define GPT_ENTRY_SECTORS   (GPT_ENTRIES * GPT_ENTRY_SIZE / SECTOR_SIZE)
#define GPT_HEADER_SIZE	    92u
#define GPT_REVISION	    0x00010000u
#define GPT_FIRST_USABLE    (2u + GPT_ENTRY_SECTORS)
#define PART_START	    2048u /* 1 MiB: aligned for flash memory and 4K-sector disks */
#define MBR_TYPE_PROTECTIVE 0xeeu

/* FAT32 inside the partition (see tests/mkfat32.c for the same layout). */
#define SEC_PER_CLUS	   1u
#define RESERVED_SECTORS   32u
#define NUM_FATS	   2u
#define FSINFO_SECTOR	   1u
#define BACKUP_BOOT	   6u
#define ROOT_CLUSTER	   2u
#define MIN_FAT32_CLUSTERS 65525u /* fewer would make it FAT16 ("FAT Type Determination") */
#define DIR_ENTRY_SIZE	   32u
#define DIR_ENTRIES	   (SECTOR_SIZE * SEC_PER_CLUS / DIR_ENTRY_SIZE)
#define MAX_DIRS	   16u
#define FAT_MEDIA	   0x0ffffff8u
#define FAT_EOC		   0x0fffffffu
#define ATTR_DIRECTORY	   0x10u
#define ATTR_ARCHIVE	   0x20u
#define ATTR_VOLUME_ID	   0x08u
#define MEDIA_FIXED	   0xf8u
/* 2026-01-01 00:00 ("Directory Entry": bits 15-9 years since 1980, 8-5 month, 4-0 day). */
#define FAT_DATE	   (((2026u - 1980u) << 9) | (1u << 5) | 1u)

/* EFI system partition type (5.3.3, table 5.7), and our own fixed disk and partition
 * GUIDs (random version 4 values), all in the on-disk byte order (first three fields
 * little-endian). */
static const uint8_t guid_esp[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
				     0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
static const uint8_t guid_disk[16] = {0x6f, 0x1d, 0x3a, 0x52, 0x8e, 0x0c, 0x4b, 0x47,
				      0x9a, 0x21, 0x5d, 0x0e, 0x3c, 0x71, 0x0d, 0x01};
static const uint8_t guid_part[16] = {0x11, 0x7c, 0x52, 0x9e, 0x4d, 0x2a, 0x6e, 0x48,
				      0xb3, 0x05, 0x7f, 0x91, 0x0a, 0x64, 0x0d, 0x01};

static uint8_t *image;
static uint64_t disk_sectors;
static uint32_t part_sectors, fat_size, clusters, next_cluster = ROOT_CLUSTER + 1;

struct dir {
	char name[12];	  /* 8.3 name as given, for lookups */
	uint32_t cluster; /* its one cluster */
	uint32_t parent;  /* parent's cluster; 0 for the root's children ("..") */
	uint32_t used;	  /* entries used in its cluster */
};
static struct dir dirs[MAX_DIRS];
static uint32_t ndirs;

static void put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, v);
	put16(p + 2, v >> 16);
}

static void put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v);
	put32(p + 4, (uint32_t)(v >> 32));
}

static uint8_t *sector(uint64_t n)
{
	return image + n * SECTOR_SIZE;
}

/* CRC-32 as GPT uses it (UEFI 2.10, appendix F: the ISO 3309 / IEEE 802.3 polynomial,
 * reflected, 0xedb88320, starting from and finished with all ones). */
static uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t c = 0xffffffffu;

	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
	}
	return ~c;
}

/* ---- FAT32 in the partition ---- */

static uint8_t *part_sector(uint32_t n)
{
	return sector(PART_START + (uint64_t)n);
}

static uint32_t first_data_sector(void)
{
	return RESERVED_SECTORS + NUM_FATS * fat_size;
}

static uint8_t *cluster_data(uint32_t c)
{
	return part_sector(first_data_sector() + (c - 2) * SEC_PER_CLUS);
}

static void set_fat(uint32_t cluster, uint32_t value)
{
	for (uint32_t f = 0; f < NUM_FATS; f++)
		put32(part_sector(RESERVED_SECTORS + f * fat_size) + cluster * 4, value);
}

static int new_cluster(uint32_t *out)
{
	if (next_cluster - 2 >= clusters) {
		fprintf(stderr, "mkdisk: partition full\n");
		return -1;
	}
	*out = next_cluster++;
	set_fat(*out, FAT_EOC);
	return 0;
}

/* name as an 11-byte short name ("8.3 names"): upper case letters, digits and _ - only. */
static int short_name(const char *name, size_t len, uint8_t out[11])
{
	size_t base = len, ext = 0;

	for (size_t i = 0; i < len; i++)
		if (name[i] == '.') {
			base = i;
			ext = len - i - 1;
			break;
		}
	if (base == 0 || base > 8 || ext > 3)
		return -1;
	memset(out, ' ', 11);
	for (size_t i = 0; i < len; i++) {
		char c = name[i];

		if (i == base)
			continue;
		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return -1;
		out[i < base ? i : 8 + (i - base - 1)] = (uint8_t)c;
	}
	return 0;
}

/* The next free entry of directory d, or NULL if its cluster is full. */
static uint8_t *dir_entry(struct dir *d)
{
	if (d->used >= DIR_ENTRIES) {
		fprintf(stderr, "mkdisk: too many entries in a folder\n");
		return NULL;
	}
	return cluster_data(d->cluster) + d->used++ * DIR_ENTRY_SIZE;
}

static void fill_entry(uint8_t *e, const uint8_t name[11], uint8_t attr, uint32_t cluster,
		       uint32_t size)
{
	memcpy(e, name, 11);
	e[11] = attr;
	put16(e + 16, FAT_DATE); /* created, accessed and written on the same fixed date */
	put16(e + 18, FAT_DATE);
	put16(e + 20, cluster >> 16);
	put16(e + 24, FAT_DATE);
	put16(e + 26, cluster & 0xffffu);
	put32(e + 28, size);
}

/* The folder name (len bytes) inside parent, made if it does not exist yet. */
static struct dir *subdir(struct dir *parent, const char *name, size_t len)
{
	uint8_t sn[11];

	if (len > 11 || short_name(name, len, sn) != 0) {
		fprintf(stderr, "mkdisk: bad folder name %.*s\n", (int)len, name);
		return NULL;
	}
	for (uint32_t i = 0; i < ndirs; i++)
		if (dirs[i].parent == (parent->cluster == ROOT_CLUSTER ? 0 : parent->cluster) &&
		    dirs[i].cluster != ROOT_CLUSTER && strlen(dirs[i].name) == len &&
		    memcmp(dirs[i].name, name, len) == 0)
			return &dirs[i];
	if (ndirs == MAX_DIRS) {
		fprintf(stderr, "mkdisk: too many folders\n");
		return NULL;
	}
	struct dir *d = &dirs[ndirs++];
	uint8_t *e = dir_entry(parent);

	if (!e || new_cluster(&d->cluster) != 0)
		return NULL;
	memcpy(d->name, name, len);
	d->name[len] = '\0';
	d->parent = parent->cluster == ROOT_CLUSTER ? 0 : parent->cluster;
	fill_entry(e, sn, ATTR_DIRECTORY, d->cluster, 0);

	/* "." and ".." ("FAT Directory Structure"); ".." of a root child is cluster 0. */
	static const uint8_t dot[11] = {'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
	static const uint8_t dotdot[11] = {'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};

	fill_entry(dir_entry(d), dot, ATTR_DIRECTORY, d->cluster, 0);
	fill_entry(dir_entry(d), dotdot, ATTR_DIRECTORY, d->parent, 0);
	return d;
}

/* Copy the host file src to dest ("EFI/BOOT/BOOTX64.EFI") in the partition. */
static int add_file(const char *dest, const char *src)
{
	struct dir *d = &dirs[0];
	const char *p = dest, *slash;

	while ((slash = strchr(p, '/')) != NULL) {
		d = subdir(d, p, (size_t)(slash - p));
		if (!d)
			return -1;
		p = slash + 1;
	}

	uint8_t sn[11];
	uint8_t *e = dir_entry(d);
	FILE *f = fopen(src, "rb");

	if (!e || !f || short_name(p, strlen(p), sn) != 0) {
		fprintf(stderr, "mkdisk: cannot add %s as %s\n", src, dest);
		if (f)
			fclose(f);
		return -1;
	}
	uint32_t size = 0, first = 0, prev = 0, c;
	size_t n;
	uint8_t buf[SECTOR_SIZE * SEC_PER_CLUS];

	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		if (new_cluster(&c) != 0) {
			fclose(f);
			return -1;
		}
		memcpy(cluster_data(c), buf, n);
		if (prev)
			set_fat(prev, c);
		else
			first = c;
		prev = c;
		size += (uint32_t)n;
	}
	fclose(f);
	fill_entry(e, sn, ATTR_ARCHIVE, first, size);
	return 0;
}

static void boot_sector(uint8_t *b)
{
	/* BPB and FAT32 extended fields ("Boot Sector and BPB"). */
	b[0] = 0xeb;
	b[1] = 0x58;
	b[2] = 0x90;
	memcpy(b + 3, "WYRM OS ", 8);
	put16(b + 11, SECTOR_SIZE);
	b[13] = SEC_PER_CLUS;
	put16(b + 14, RESERVED_SECTORS);
	b[16] = NUM_FATS;
	b[21] = MEDIA_FIXED;
	put16(b + 24, 63); /* sectors per track and heads: unused, the usual LBA values */
	put16(b + 26, 255);
	put32(b + 28, PART_START); /* hidden sectors: where the partition starts */
	put32(b + 32, part_sectors);
	put32(b + 36, fat_size);
	put32(b + 44, ROOT_CLUSTER);
	put16(b + 48, FSINFO_SECTOR);
	put16(b + 50, BACKUP_BOOT);
	b[64] = 0x80;
	b[66] = 0x29;
	put32(b + 67, 0x05001001u); /* volume serial number */
	memcpy(b + 71, "WYRM OS    ", 11);
	memcpy(b + 82, "FAT32   ", 8);
	b[510] = 0x55;
	b[511] = 0xaa;
}

static int make_fat32(void)
{
	/* FAT size ("FAT Type Determination", the FATSz computation for FAT32). */
	uint32_t tmp1 = part_sectors - RESERVED_SECTORS;
	uint32_t tmp2 = (256u * SEC_PER_CLUS + NUM_FATS) / 2u;

	fat_size = (tmp1 + tmp2 - 1) / tmp2;
	clusters = (part_sectors - first_data_sector()) / SEC_PER_CLUS;
	if (clusters < MIN_FAT32_CLUSTERS) {
		fprintf(stderr, "mkdisk: the partition is too small for FAT32\n");
		return -1;
	}
	boot_sector(part_sector(0));
	memcpy(part_sector(BACKUP_BOOT), part_sector(0), SECTOR_SIZE);
	set_fat(0, FAT_MEDIA);
	set_fat(1, FAT_EOC);
	set_fat(ROOT_CLUSTER, FAT_EOC);
	dirs[0].cluster = ROOT_CLUSTER;
	ndirs = 1;
	fill_entry(dir_entry(&dirs[0]), (const uint8_t *)"WYRM OS    ", ATTR_VOLUME_ID, 0, 0);
	return 0;
}

static void finish_fat32(void)
{
	/* "FAT32 FSInfo Sector Structure", and its backup after the backup boot sector. */
	uint8_t *s = part_sector(FSINFO_SECTOR);

	put32(s, 0x41615252u);
	put32(s + 484, 0x61417272u);
	put32(s + 488, clusters - (next_cluster - 2));
	put32(s + 492, next_cluster);
	put32(s + 508, 0xaa550000u);
	memcpy(part_sector(BACKUP_BOOT + 1), s, SECTOR_SIZE);
}

/* ---- GPT ---- */

/* Header at lba, describing entries at entries_lba, with the other copy at alt_lba. */
static void gpt_header(uint64_t lba, uint64_t alt_lba, uint64_t entries_lba, uint32_t entries_crc)
{
	uint8_t *h = sector(lba);

	memcpy(h, "EFI PART", 8);
	put32(h + 8, GPT_REVISION);
	put32(h + 12, GPT_HEADER_SIZE);
	put64(h + 24, lba);
	put64(h + 32, alt_lba);
	put64(h + 40, GPT_FIRST_USABLE);
	put64(h + 48, disk_sectors - 2 - GPT_ENTRY_SECTORS); /* last usable */
	memcpy(h + 56, guid_disk, 16);
	put64(h + 72, entries_lba);
	put32(h + 80, GPT_ENTRIES);
	put32(h + 84, GPT_ENTRY_SIZE);
	put32(h + 88, entries_crc);
	put32(h + 16, crc32(h, GPT_HEADER_SIZE)); /* computed with this field still zero */
}

static void make_gpt(void)
{
	/* Protective MBR (5.2.3): one partition of type 0xee covering the disk. */
	uint8_t *mbr = sector(0), *pe = mbr + 446;
	uint64_t mbr_size = disk_sectors - 1 > 0xffffffffu ? 0xffffffffu : disk_sectors - 1;

	pe[1] = 0x00; /* starting CHS 0/0/2 */
	pe[2] = 0x02;
	pe[4] = MBR_TYPE_PROTECTIVE;
	pe[5] = pe[6] = pe[7] = 0xff; /* ending CHS: past what CHS can describe */
	put32(pe + 8, 1);
	put32(pe + 12, (uint32_t)mbr_size);
	mbr[510] = 0x55;
	mbr[511] = 0xaa;

	/* One partition entry (5.3.3): the EFI system partition, named in UTF-16LE. */
	uint8_t *entries = sector(2), *e = entries;
	static const char part_name[] = "EFI system partition";

	memcpy(e, guid_esp, 16);
	memcpy(e + 16, guid_part, 16);
	put64(e + 32, PART_START);
	put64(e + 40, PART_START + (uint64_t)part_sectors - 1);
	for (size_t i = 0; part_name[i]; i++)
		put16(e + 56 + 2 * i, (uint8_t)part_name[i]);

	/* The backup entries and header end the disk (5.3.2). */
	uint64_t backup_entries = disk_sectors - 1 - GPT_ENTRY_SECTORS;
	uint32_t entries_crc = crc32(entries, GPT_ENTRIES * GPT_ENTRY_SIZE);

	memcpy(sector(backup_entries), entries, GPT_ENTRIES * GPT_ENTRY_SIZE);
	gpt_header(1, disk_sectors - 1, 2, entries_crc);
	gpt_header(disk_sectors - 1, 1, backup_entries, entries_crc);
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: %s IMAGE SIZE_MIB DEST=SOURCE...\n", argv[0]);
		return 2;
	}
	unsigned long mib = strtoul(argv[2], NULL, 0);

	if (mib < 40 || mib > 4096) {
		fprintf(stderr, "mkdisk: size must be 40 to 4096 MiB\n");
		return 1;
	}
	disk_sectors = (uint64_t)mib * MIB_SECTORS;
	/* The partition runs from 1 MiB to the last usable sector before the backup GPT. */
	part_sectors = (uint32_t)(disk_sectors - 2 - GPT_ENTRY_SECTORS - PART_START + 1);
	image = calloc(disk_sectors, SECTOR_SIZE);
	if (!image || make_fat32() != 0)
		return 1;
	for (int i = 3; i < argc; i++) {
		char *eq = strchr(argv[i], '=');

		if (!eq) {
			fprintf(stderr, "mkdisk: expected DEST=SOURCE, got %s\n", argv[i]);
			return 1;
		}
		*eq = '\0';
		if (add_file(argv[i], eq + 1) != 0)
			return 1;
	}
	finish_fat32();
	make_gpt();

	/* Write only sectors holding data and seek over the zeros, so the image is sparse. */
	static const uint8_t zero[SECTOR_SIZE];
	FILE *out = fopen(argv[1], "wb");
	int ok = out != NULL;

	for (uint64_t n = 0; ok && n < disk_sectors; n++) {
		if (memcmp(sector(n), zero, SECTOR_SIZE) == 0 && n + 1 < disk_sectors)
			continue;
		ok = fseek(out, (long)(n * SECTOR_SIZE), SEEK_SET) == 0 &&
		     fwrite(sector(n), SECTOR_SIZE, 1, out) == 1;
	}
	if (!ok || fclose(out) != 0) {
		fprintf(stderr, "mkdisk: cannot write %s\n", argv[1]);
		return 1;
	}
	return 0;
}
