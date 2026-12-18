/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * GUID Partition Table reader, written from the UEFI Specification 2.10, chapter 5
 * ("GUID Partition Table (GPT) Disk Layout"); section numbers below refer to it. A disk
 * is untrusted input: the header and the entry array must match their CRC-32s, every
 * size and position is checked against the disk, and every partition must lie in the
 * usable area without overlapping another. Partitions become block devices that only
 * reach their own sectors.
 */

#include "gpt.h"
#include "lib/crc32.h"

#define GPT_SECTOR_SIZE	    512u
#define GPT_PRIMARY_LBA	    1u
#define GPT_HEADER_MIN	    92u	 /* the header size of revision 1.0 (5.3.2, table 5.5) */
#define GPT_ENTRY_SIZE	    128u /* the only entry size accepted (a power of two from 128) */
#define GPT_ENTRIES_PER_SEC (GPT_SECTOR_SIZE / GPT_ENTRY_SIZE)

/* Header fields (5.3.2, table 5.5): byte offsets. */
#define HDR_SIGNATURE	 0
#define HDR_HEADER_SIZE	 12
#define HDR_HEADER_CRC	 16
#define HDR_MY_LBA	 24
#define HDR_FIRST_USABLE 40
#define HDR_LAST_USABLE	 48
#define HDR_ENTRIES_LBA	 72
#define HDR_NUM_ENTRIES	 80
#define HDR_ENTRY_SIZE	 84
#define HDR_ENTRIES_CRC	 88

/* Entry fields (5.3.3, table 5.6). */
#define ENT_TYPE_GUID	0
#define ENT_UNIQUE_GUID 16
#define ENT_FIRST_LBA	32
#define ENT_LAST_LBA	40

static u32 get32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u64 get64(const u8 *p)
{
	return (u64)get32(p) | (u64)get32(p + 4) << 32;
}

/* The parts of a header gpt_scan uses, once checked. */
struct gpt_header {
	u64 first_usable, last_usable, entries_lba;
	u32 num_entries, entries_crc, entries_sectors;
};

/* Read and check the header at lba (5.3.2: "Validating a GPT"). */
static bool read_header(const struct block_dev *disk, u64 lba, struct gpt_header *h)
{
	u8 s[GPT_SECTOR_SIZE];
	static const u8 signature[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};

	if (block_read(disk, lba, s, 1) != 0)
		return false;
	for (u32 i = 0; i < sizeof(signature); i++)
		if (s[HDR_SIGNATURE + i] != signature[i])
			return false;

	u32 size = get32(s + HDR_HEADER_SIZE);

	if (size < GPT_HEADER_MIN || size > GPT_SECTOR_SIZE)
		return false;

	/* The CRC covers the header with its own CRC field taken as zero. */
	u32 stored = get32(s + HDR_HEADER_CRC);
	u32 crc = crc32_update(CRC32_INIT, s, HDR_HEADER_CRC);
	static const u8 zero[4];

	crc = crc32_update(crc, zero, sizeof(zero));
	crc = crc32_update(crc, s + HDR_HEADER_CRC + 4, size - HDR_HEADER_CRC - 4);
	if (crc32_final(crc) != stored || get64(s + HDR_MY_LBA) != lba)
		return false;

	h->first_usable = get64(s + HDR_FIRST_USABLE);
	h->last_usable = get64(s + HDR_LAST_USABLE);
	h->entries_lba = get64(s + HDR_ENTRIES_LBA);
	h->num_entries = get32(s + HDR_NUM_ENTRIES);
	h->entries_crc = get32(s + HDR_ENTRIES_CRC);
	if (get32(s + HDR_ENTRY_SIZE) != GPT_ENTRY_SIZE || h->num_entries == 0 ||
	    h->num_entries > GPT_MAX_ENTRIES)
		return false;
	h->entries_sectors = (h->num_entries + GPT_ENTRIES_PER_SEC - 1) / GPT_ENTRIES_PER_SEC;

	/* The usable area lies on the disk, after the primary table and before the backup. */
	if (h->first_usable > h->last_usable || h->first_usable <= GPT_PRIMARY_LBA ||
	    h->last_usable >= disk->sectors - 1)
		return false;
	/* The entry array lies on the disk, outside the usable area and the header. */
	if (h->entries_lba > disk->sectors)
		return false;
	u64 end = h->entries_lba + h->entries_sectors; /* no overflow: checked just above */

	if (end > disk->sectors)
		return false;
	if (!(end <= h->first_usable || h->entries_lba > h->last_usable))
		return false;
	return !(lba >= h->entries_lba && lba < end);
}

static bool guid_is_zero(const u8 *g)
{
	u8 any = 0;

	for (u32 i = 0; i < 16; i++)
		any |= g[i];
	return any == 0;
}

/* Partition reads: the block layer has checked the range against the partition. */
static int part_read(void *ctx, u64 sector, void *buf, u32 count)
{
	const struct gpt_part *p = ctx;

	return block_read(p->disk, p->first + sector, buf, count);
}

static int part_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	const struct gpt_part *p = ctx;

	return block_write(p->disk, p->first + sector, buf, count);
}

static void name_part(struct gpt_part *p)
{
	u32 n = 0;
	const char *d = p->disk->name ? p->disk->name : "disk";
	char digits[10];
	u32 nd = 0;

	while (d[n] && n < sizeof(p->name) - 1 - 1 - 3) {
		p->name[n] = d[n];
		n++;
	}
	p->name[n++] = 'p';
	for (u32 v = p->entry; v && nd < sizeof(digits); v /= 10)
		digits[nd++] = (char)('0' + v % 10);
	while (nd && n < sizeof(p->name) - 1)
		p->name[n++] = digits[--nd];
	p->name[n] = '\0';
}

/*
 * Read the entry array of h and collect the partitions in parts. Every used entry is
 * checked, also those beyond max; the CRC of the whole array must match.
 */
static int read_entries(const struct block_dev *disk, const struct gpt_header *h,
			struct gpt_part *parts, int max)
{
	u8 s[GPT_SECTOR_SIZE];
	u32 crc = CRC32_INIT;
	int found = 0;

	for (u32 sec = 0; sec < h->entries_sectors; sec++) {
		if (block_read(disk, h->entries_lba + sec, s, 1) != 0)
			return -1;
		for (u32 k = 0; k < GPT_ENTRIES_PER_SEC; k++) {
			u32 index = sec * GPT_ENTRIES_PER_SEC + k;
			const u8 *e = s + k * GPT_ENTRY_SIZE;

			if (index >= h->num_entries)
				break;
			crc = crc32_update(crc, e, GPT_ENTRY_SIZE);
			if (guid_is_zero(e + ENT_TYPE_GUID))
				continue; /* unused entry */

			u64 first = get64(e + ENT_FIRST_LBA), last = get64(e + ENT_LAST_LBA);

			if (first > last || first < h->first_usable || last > h->last_usable)
				return -1;
			for (int j = 0; j < found; j++) {
				u64 jf = parts[j].first, jl = jf + parts[j].blk.sectors - 1;

				if (first <= jl && jf <= last)
					return -1; /* overlaps a partition kept before */
			}
			if (found == max)
				continue;
			struct gpt_part *p = &parts[found++];

			p->disk = disk;
			p->first = first;
			p->entry = index + 1;
			for (u32 b = 0; b < GPT_GUID_LEN; b++)
				p->guid[b] = e[ENT_UNIQUE_GUID + b];
			name_part(p);
			p->blk.name = p->name;
			p->blk.sectors = last - first + 1;
			p->blk.sector_size = disk->sector_size;
			p->blk.read_only = disk->read_only;
			p->blk.ctx = p;
			p->blk.read = part_read;
			p->blk.write = part_write;
		}
	}
	return crc32_final(crc) == h->entries_crc ? found : -1;
}

int gpt_scan(const struct block_dev *disk, struct gpt_part *parts, int max, bool *backup)
{
	struct gpt_header h;

	*backup = false;
	if (!disk || disk->sector_size != GPT_SECTOR_SIZE || disk->sectors < 3 || max < 0)
		return -1;
	/* The primary table first; if it is damaged, the backup in the last sector (5.3.2). */
	if (read_header(disk, GPT_PRIMARY_LBA, &h)) {
		int n = read_entries(disk, &h, parts, max);

		if (n >= 0)
			return n;
	}
	if (!read_header(disk, disk->sectors - 1, &h))
		return -1;
	*backup = true;
	return read_entries(disk, &h, parts, max);
}
