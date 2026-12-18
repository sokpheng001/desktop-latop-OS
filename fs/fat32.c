/*
 * Project: Wyrm OS
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * FAT32, written from Microsoft's "FAT32 File System Specification" (FAT:
 * General Overview of On-Disk Format, version 1.03, 2000; section names below refer to
 * it). Every value read from the disk is checked before it is used, so a damaged or
 * hostile volume makes a call fail instead of reading outside the volume or looping.
 */

#include "fs/fat32.h"
#include "lib/string.h"

/* Boot sector and BPB fields: byte offsets ("Boot Sector and BPB"). */
#define BPB_BYTS_PER_SEC 11u
#define BPB_SEC_PER_CLUS 13u
#define BPB_RSVD_SEC_CNT 14u
#define BPB_NUM_FATS	 16u
#define BPB_ROOT_ENT_CNT 17u
#define BPB_TOT_SEC16	 19u
#define BPB_FAT_SZ16	 22u
#define BPB_TOT_SEC32	 32u
#define BPB_FAT_SZ32	 36u
#define BPB_ROOT_CLUS	 44u
#define BPB_FS_INFO	 48u
#define BS_VOL_LAB	 71u
#define BS_SIGNATURE	 510u
#define BS_LABEL_LEN	 11u

/* FSInfo sector ("FAT32 FSInfo Sector Structure and Backup Boot Sector"). */
#define FSI_LEAD_SIG	0u
#define FSI_STRUC_SIG	484u
#define FSI_FREE_COUNT	488u
#define FSI_NXT_FREE	492u
#define FSI_TRAIL_SIG	508u
#define FSI_LEAD_VALUE	0x41615252u
#define FSI_STRUC_VALUE 0x61417272u
#define FSI_TRAIL_VALUE 0xaa550000u

/* Largest cluster the specification allows (32 KiB). */
#define FAT32_MAX_CLUSTER_BYTES 32768u
/* Fewer data clusters than this makes a volume FAT12 or FAT16 ("FAT Type Determination"). */
#define FAT32_MIN_CLUSTERS	65525u

/* FAT entries ("FAT Data Structure"): only the low 28 bits count. */
#define FAT_ENTRY_SIZE	    4u
#define FAT_ENTRY_MASK	    0x0fffffffu
#define FAT_EOC_MIN	    0x0ffffff8u /* this value or above ends a chain */
#define FAT_EOC		    0x0fffffffu /* the end-of-chain mark written */
#define FAT_FREE	    0u		/* a free cluster's entry */
#define FAT_RESERVED_BITS   0xf0000000u /* kept as they are when an entry is written */
#define FAT_FIRST_CLUSTER   2u
#define FAT_ENTRIES_PER_SEC (FAT32_SECTOR_SIZE / FAT_ENTRY_SIZE)

/* Directory entries ("FAT Directory Structure"). */
#define DIR_ENTRY_SIZE	    32u
#define DIR_NAME_LEN	    11u
#define DIR_ATTR	    11u
#define DIR_FST_CLUS_HI	    20u
#define DIR_FST_CLUS_LO	    26u
#define DIR_FILE_SIZE	    28u
#define DIR_END		    0x00u /* this entry and all after it are free */
#define DIR_FREE	    0xe5u /* this entry is free */
#define ATTR_DIRECTORY	    0x10u
#define ATTR_VOLUME_ID	    0x08u
#define ATTR_LONG_NAME	    0x0fu /* long-name part, ignored: only short names are matched */
#define ATTR_LONG_NAME_MASK 0x3fu

static u32 le16(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8;
}

static u32 le32(const u8 *p)
{
	return le16(p) | le16(p + 2) << 16;
}

/* Make sector the one held in fs->buf. */
static int load(struct fat32 *fs, u64 sector)
{
	if (fs->cached == sector)
		return 0;
	if (block_read(fs->dev, sector, fs->buf, 1) != 0) {
		fs->cached = FAT32_NO_SECTOR;
		return -1;
	}
	fs->cached = sector;
	return 0;
}

static bool cluster_valid(const struct fat32 *fs, u32 cluster)
{
	return cluster >= FAT_FIRST_CLUSTER && cluster - FAT_FIRST_CLUSTER < fs->clusters;
}

static u64 cluster_sector(const struct fat32 *fs, u32 cluster)
{
	return fs->data_start + (u64)(cluster - FAT_FIRST_CLUSTER) * fs->sec_per_clus;
}

/*
 * The cluster after cluster in its chain. Returns 1 and sets *next, 0 at the end of the
 * chain, or -1 if the entry points outside the volume (free, reserved or bad clusters
 * included) or the FAT cannot be read.
 */
static int next_cluster(struct fat32 *fs, u32 cluster, u32 *next)
{
	if (load(fs, fs->fat_start + cluster / FAT_ENTRIES_PER_SEC) != 0)
		return -1;

	u32 v = le32(fs->buf + cluster % FAT_ENTRIES_PER_SEC * FAT_ENTRY_SIZE) & FAT_ENTRY_MASK;

	if (v >= FAT_EOC_MIN)
		return 0;
	if (!cluster_valid(fs, v))
		return -1;
	*next = v;
	return 1;
}

int fat32_mount(struct fat32 *fs, const struct block_dev *dev)
{
	fs->dev = dev;
	fs->cached = FAT32_NO_SECTOR;
	if (!dev || dev->sector_size != FAT32_SECTOR_SIZE || load(fs, 0) != 0)
		return -1;

	const u8 *b = fs->buf;
	u32 spc = b[BPB_SEC_PER_CLUS];
	u32 rsvd = le16(b + BPB_RSVD_SEC_CNT);
	u32 nfats = b[BPB_NUM_FATS];
	u32 fat_sz = le32(b + BPB_FAT_SZ32);
	u64 total = le16(b + BPB_TOT_SEC16) ? le16(b + BPB_TOT_SEC16) : le32(b + BPB_TOT_SEC32);
	u64 data_start = rsvd + (u64)nfats * fat_sz;

	/* A FAT32 volume has no fixed root directory and no 16-bit FAT size ("Boot Sector
	 * and BPB"). */
	if (b[BS_SIGNATURE] != 0x55 || b[BS_SIGNATURE + 1] != 0xaa ||
	    le16(b + BPB_BYTS_PER_SEC) != FAT32_SECTOR_SIZE || spc == 0 || (spc & (spc - 1)) ||
	    spc * FAT32_SECTOR_SIZE > FAT32_MAX_CLUSTER_BYTES || rsvd == 0 || nfats == 0 ||
	    le16(b + BPB_ROOT_ENT_CNT) != 0 || le16(b + BPB_FAT_SZ16) != 0 || fat_sz == 0 ||
	    total > dev->sectors || data_start >= total)
		return -1;

	u64 clusters = (total - data_start) / spc;

	/* Every data cluster, plus the two reserved entries, must have a FAT entry. */
	if (clusters < FAT32_MIN_CLUSTERS || clusters > FAT_EOC_MIN - FAT_FIRST_CLUSTER ||
	    (u64)fat_sz * FAT_ENTRIES_PER_SEC < clusters + FAT_FIRST_CLUSTER)
		return -1;

	fs->sec_per_clus = spc;
	fs->fat_start = rsvd;
	fs->data_start = (u32)data_start;
	fs->clusters = (u32)clusters;
	fs->root_cluster = le32(b + BPB_ROOT_CLUS);
	fs->fat_size = fat_sz;
	fs->fats = nfats;
	fs->next_free = FAT_FIRST_CLUSTER;
	fs->free_count = FAT32_FREE_UNKNOWN;
	fs->fsinfo = le16(b + BPB_FS_INFO);
	fs->fsinfo_dirty = false;
	if (!cluster_valid(fs, fs->root_cluster))
		return -1;

	usize n = BS_LABEL_LEN;

	while (n > 0 && b[BS_VOL_LAB + n - 1] == ' ')
		n--;
	memcpy(fs->label, b + BS_VOL_LAB, n);
	fs->label[n] = '\0';

	/* The FSInfo sector lies in the reserved area after the boot sector; with a wrong
	 * signature, or out-of-range values, there are no hints. */
	if (fs->fsinfo == 0 || fs->fsinfo >= rsvd || load(fs, fs->fsinfo) != 0 ||
	    le32(fs->buf + FSI_LEAD_SIG) != FSI_LEAD_VALUE ||
	    le32(fs->buf + FSI_STRUC_SIG) != FSI_STRUC_VALUE ||
	    le32(fs->buf + FSI_TRAIL_SIG) != FSI_TRAIL_VALUE) {
		fs->fsinfo = 0;
		return 0;
	}
	u32 count = le32(fs->buf + FSI_FREE_COUNT), next = le32(fs->buf + FSI_NXT_FREE);

	if (count <= fs->clusters)
		fs->free_count = count;
	if (cluster_valid(fs, next))
		fs->next_free = next;
	return 0;
}

/* "hello.txt" -> "HELLO   TXT"; -1 if name is not a plain 8.3 name. */
static int short_name(const char *name, u8 out[DIR_NAME_LEN])
{
	usize i = 0, len = 0, limit = 8;

	memset(out, ' ', DIR_NAME_LEN);
	for (const char *p = name; *p; p++) {
		char c = *p;

		if (c == '.') {
			if (i >= 8 || len == 0)
				return -1; /* a second dot, or no base name */
			i = 8;
			len = 0;
			limit = 3;
			continue;
		}
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') ||
		    len == limit)
			return -1;
		out[i + len++] = (u8)c;
	}
	return out[0] != ' ' && !(i == 8 && len == 0) ? 0 : -1;
}

/* c if it is printable ASCII, else '?'. */
static char printable(u8 c)
{
	return c >= 0x20 && c < 0x7f ? (char)c : '?';
}

static bool name_equal(const u8 *a, const u8 *b)
{
	for (usize i = 0; i < DIR_NAME_LEN; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

/* Fill *out from directory entry e. */
static void entry_file(const u8 *e, struct fat32_file *out)
{
	out->first_cluster = le16(e + DIR_FST_CLUS_HI) << 16 | le16(e + DIR_FST_CLUS_LO);
	out->size = le32(e + DIR_FILE_SIZE);
	out->directory = (e[DIR_ATTR] & ATTR_DIRECTORY) != 0;
}

/*
 * Walk the root directory's files and directories (not free entries, long-name parts or
 * the volume label). Stops at the one whose name is want, or if want is NULL at the
 * index-th, and copies its entry to entry (and if at is not NULL, the sector and byte
 * offset it was found at to at[0] and at[1]). Returns 0 if found, 1 if the directory
 * ended first, -1 on a read error or a damaged chain.
 */
static int root_entry(struct fat32 *fs, const u8 *want, u32 index, u8 entry[DIR_ENTRY_SIZE],
		      u64 at[2])
{
	u32 cluster = fs->root_cluster;
	u32 seen = 0;

	/* A chain longer than the volume has clusters must contain a loop. */
	for (u32 walked = 0; walked < fs->clusters; walked++) {
		for (u32 s = 0; s < fs->sec_per_clus; s++) {
			if (load(fs, cluster_sector(fs, cluster) + s) != 0)
				return -1;
			for (u32 off = 0; off < FAT32_SECTOR_SIZE; off += DIR_ENTRY_SIZE) {
				const u8 *e = fs->buf + off;
				u32 attr = e[DIR_ATTR];

				if (e[0] == DIR_END)
					return 1;
				if (e[0] == DIR_FREE ||
				    (attr & ATTR_LONG_NAME_MASK) == ATTR_LONG_NAME ||
				    (attr & ATTR_VOLUME_ID))
					continue;
				if (want ? name_equal(e, want) : seen++ == index) {
					memcpy(entry, e, DIR_ENTRY_SIZE);
					if (at) {
						at[0] = cluster_sector(fs, cluster) + s;
						at[1] = off;
					}
					return 0;
				}
			}
		}
		int r = next_cluster(fs, cluster, &cluster);

		if (r != 1)
			return r == 0 ? 1 : -1; /* chain ended (no end marker), or damaged */
	}
	return -1;
}

int fat32_find(struct fat32 *fs, const char *name, struct fat32_file *out)
{
	u8 want[DIR_NAME_LEN], e[DIR_ENTRY_SIZE];

	if (short_name(name, want) != 0 || root_entry(fs, want, 0, e, NULL) != 0)
		return -1;
	entry_file(e, out);
	return 0;
}

int fat32_readdir(struct fat32 *fs, u32 index, char name[FAT32_NAME_SIZE], struct fat32_file *out)
{
	u8 e[DIR_ENTRY_SIZE];
	int r = root_entry(fs, NULL, index, e, NULL);

	if (r != 0)
		return r;
	entry_file(e, out);

	/* "HELLO   TXT" -> "HELLO.TXT": base and extension without their padding. Bytes that
	 * are not printable ASCII become '?': a name on a hostile disk must not carry
	 * terminal control sequences to the console that lists it. */
	usize n = 0;

	for (usize i = 0; i < 8 && e[i] != ' '; i++)
		name[n++] = printable(e[i]);
	if (e[8] != ' ')
		name[n++] = '.';
	for (usize i = 8; i < DIR_NAME_LEN && e[i] != ' '; i++)
		name[n++] = printable(e[i]);
	name[n] = '\0';
	return 0;
}

long fat32_read(struct fat32 *fs, const struct fat32_file *f, u32 offset, void *buf, u32 len)
{
	if (offset >= f->size || len == 0)
		return 0;
	if (len > f->size - offset)
		len = f->size - offset;

	u32 cluster_bytes = fs->sec_per_clus * FAT32_SECTOR_SIZE;
	u32 cluster = f->first_cluster;

	if (!cluster_valid(fs, cluster))
		return -1;
	/* Walk to the cluster holding offset; the file size bounds the walk. */
	for (u32 skip = offset / cluster_bytes; skip > 0; skip--)
		if (next_cluster(fs, cluster, &cluster) != 1)
			return -1;

	u8 *dst = buf;
	u32 pos = offset % cluster_bytes; /* byte position inside the current cluster */
	u32 copied = 0;

	while (copied < len) {
		u32 in_sector = pos % FAT32_SECTOR_SIZE;
		u32 n = FAT32_SECTOR_SIZE - in_sector;

		if (n > len - copied)
			n = len - copied;
		if (load(fs, cluster_sector(fs, cluster) + pos / FAT32_SECTOR_SIZE) != 0)
			return -1;
		memcpy(dst + copied, fs->buf + in_sector, n);
		copied += n;
		pos += n;
		/* The chain must go on as long as the file size says there is more. */
		if (pos == cluster_bytes && copied < len) {
			if (next_cluster(fs, cluster, &cluster) != 1)
				return -1;
			pos = 0;
		}
	}
	return (long)copied;
}

/* Cluster's FAT entry (low 28 bits) from the first FAT, in *v. */
static int fat_get(struct fat32 *fs, u32 cluster, u32 *v)
{
	if (load(fs, fs->fat_start + cluster / FAT_ENTRIES_PER_SEC) != 0)
		return -1;
	*v = le32(fs->buf + cluster % FAT_ENTRIES_PER_SEC * FAT_ENTRY_SIZE) & FAT_ENTRY_MASK;
	return 0;
}

static void put32le(u8 *p, u32 v)
{
	for (u32 i = 0; i < 4; i++)
		p[i] = (u8)(v >> (8 * i));
}

/* Write count and next_free into the FSInfo sector (its other bytes kept). */
static int fsinfo_write(struct fat32 *fs, u32 count)
{
	if (load(fs, fs->fsinfo) != 0)
		return -1;
	put32le(fs->buf + FSI_FREE_COUNT, count);
	put32le(fs->buf + FSI_NXT_FREE, fs->next_free);
	if (block_write(fs->dev, fs->fsinfo, fs->buf, 1) != 0) {
		fs->cached = FAT32_NO_SECTOR;
		return -1;
	}
	return 0;
}

int fat32_sync(struct fat32 *fs)
{
	if (!fs->fsinfo || !fs->fsinfo_dirty)
		return 0;
	if (fsinfo_write(fs, fs->free_count) != 0)
		return -1;
	fs->fsinfo_dirty = false;
	return 0;
}

/* Set cluster's FAT entry to v in every FAT copy, keeping its top four bits ("FAT
 * Data Structure": they are reserved and must be preserved). */
static int fat_set(struct fat32 *fs, u32 cluster, u32 v)
{
	/* The count on the disk becomes unknown before the FAT it describes changes. */
	if (fs->fsinfo && !fs->fsinfo_dirty) {
		if (fsinfo_write(fs, FAT32_FREE_UNKNOWN) != 0)
			return -1;
		fs->fsinfo_dirty = true;
	}
	for (u32 k = 0; k < fs->fats; k++) {
		u64 sector = fs->fat_start + (u64)k * fs->fat_size + cluster / FAT_ENTRIES_PER_SEC;
		u8 *e = fs->buf + cluster % FAT_ENTRIES_PER_SEC * FAT_ENTRY_SIZE;

		if (load(fs, sector) != 0)
			return -1;

		u32 old = le32(e), now = (old & FAT_RESERVED_BITS) | (v & FAT_ENTRY_MASK);

		for (u32 i = 0; i < FAT_ENTRY_SIZE; i++)
			e[i] = (u8)(now >> (8 * i));
		if (block_write(fs->dev, sector, fs->buf, 1) != 0) {
			fs->cached = FAT32_NO_SECTOR; /* the buffer no longer matches the disk */
			return -1;
		}
	}
	return 0;
}

/* The next free cluster at or after from (wrapping around once), in *found. */
static int find_free(struct fat32 *fs, u32 from, u32 *found)
{
	for (u32 i = 0; i < fs->clusters; i++) {
		u32 c = FAT_FIRST_CLUSTER + (from - FAT_FIRST_CLUSTER + i) % fs->clusters, v;

		if (fat_get(fs, c, &v) != 0)
			return -1;
		if (v == FAT_FREE) {
			*found = c;
			return 0;
		}
	}
	return -1;
}

int fat32_alloc_chain(struct fat32 *fs, u32 count, u32 *first)
{
	u32 start = cluster_valid(fs, fs->next_free) ? fs->next_free : FAT_FIRST_CLUSTER;
	u32 free = 0;

	if (count == 0 || count > FAT32_ALLOC_MAX || fs->dev->read_only)
		return -1;
	/* Enough free clusters first, so a full volume is left as it was. */
	for (u32 i = 0; i < fs->clusters && free < count; i++) {
		u32 v;

		if (fat_get(fs, FAT_FIRST_CLUSTER + i, &v) != 0)
			return -1;
		free += v == FAT_FREE;
	}
	if (free < count)
		return -1;

	/* The count is unknown while the FAT changes, and known again only if every cluster
	 * was taken (a hint below count is stale: it stays unknown). */
	u32 known = fs->free_count, prev = 0, c = 0;

	fs->free_count = FAT32_FREE_UNKNOWN;
	for (u32 n = 0; n < count; n++) {
		/* The new cluster becomes the end, then the chain is linked to it. */
		if (find_free(fs, prev ? prev + 1 : start, &c) != 0 || fat_set(fs, c, FAT_EOC) != 0)
			return -1;
		if (!prev)
			*first = c;
		else if (fat_set(fs, prev, c) != 0)
			return -1;
		prev = c;
	}
	fs->next_free = cluster_valid(fs, c + 1) ? c + 1 : FAT_FIRST_CLUSTER;
	if (known != FAT32_FREE_UNKNOWN && known >= count)
		fs->free_count = known - count;
	return 0;
}

long fat32_free_chain(struct fat32 *fs, u32 first)
{
	u32 c = first, known = fs->free_count;
	long freed = 0;

	if (fs->dev->read_only || !cluster_valid(fs, first) || first == fs->root_cluster)
		return -1;
	fs->free_count = FAT32_FREE_UNKNOWN; /* known again only if the whole chain is freed */
	/* At most every cluster once: a longer chain loops. */
	for (u32 n = 0; n < fs->clusters; n++) {
		u32 next;

		if (fat_get(fs, c, &next) != 0 || next == FAT_FREE || fat_set(fs, c, FAT_FREE) != 0)
			return -1;
		freed++;
		if (next >= FAT_EOC_MIN) {
			if (known != FAT32_FREE_UNKNOWN && known + (u32)freed <= fs->clusters)
				fs->free_count = known + (u32)freed;
			return freed;
		}
		if (!cluster_valid(fs, next))
			return -1;
		c = next;
	}
	return -1;
}

/* Writing, part 2: new files. */

#define ATTR_ARCHIVE 0x20u /* set on a new file ("FAT Directory Structure") */

/* Write the sector held in fs->buf (already changed) to sector. */
static int store(struct fat32 *fs, u64 sector)
{
	if (block_write(fs->dev, sector, fs->buf, 1) != 0) {
		fs->cached = FAT32_NO_SECTOR;
		return -1;
	}
	fs->cached = sector;
	return 0;
}

/* Write len bytes of data over the chain at first, sector by sector; what is left of
 * the last cluster is zeroed, so no old data on the disk becomes part of the file. */
static int write_chain(struct fat32 *fs, u32 first, const u8 *data, u32 len)
{
	u32 cluster = first, done = 0;

	for (;;) {
		for (u32 s = 0; s < fs->sec_per_clus; s++) {
			u32 n = len - done < FAT32_SECTOR_SIZE ? len - done : FAT32_SECTOR_SIZE;

			memset(fs->buf, 0, FAT32_SECTOR_SIZE);
			memcpy(fs->buf, data + done, n);
			done += n;
			if (store(fs, cluster_sector(fs, cluster) + s) != 0)
				return -1;
		}
		if (done == len)
			return 0;
		if (next_cluster(fs, cluster, &cluster) != 1)
			return -1;
	}
}

/* Where a new directory entry goes. */
struct dir_slot {
	u64 sector;  /* 0: the directory is full */
	u32 off;     /* byte offset of the entry in sector */
	bool at_end; /* the slot holds the end mark (DIR_END), not a free entry */
	u32 last;    /* the cluster holding the end slot, or the directory's last one */
};

/*
 * Walk the root directory: -1 if a short name equal to want is in it (or on a read error
 * or a damaged chain), else 0 with the first free or end slot in *slot.
 */
static int root_slot(struct fat32 *fs, const u8 *want, struct dir_slot *slot)
{
	u32 cluster = fs->root_cluster;

	slot->sector = 0;
	for (u32 walked = 0; walked < fs->clusters; walked++) {
		slot->last = cluster;
		for (u32 s = 0; s < fs->sec_per_clus; s++) {
			u64 sector = cluster_sector(fs, cluster) + s;

			if (load(fs, sector) != 0)
				return -1;
			for (u32 off = 0; off < FAT32_SECTOR_SIZE; off += DIR_ENTRY_SIZE) {
				const u8 *e = fs->buf + off;
				u32 attr = e[DIR_ATTR];

				if ((e[0] == DIR_END || e[0] == DIR_FREE) && !slot->sector) {
					slot->sector = sector;
					slot->off = off;
					slot->at_end = e[0] == DIR_END;
				}
				if (e[0] == DIR_END)
					return 0;
				if (e[0] != DIR_FREE &&
				    (attr & ATTR_LONG_NAME_MASK) != ATTR_LONG_NAME &&
				    !(attr & ATTR_VOLUME_ID) && name_equal(e, want))
					return -1;
			}
		}
		int r = next_cluster(fs, cluster, &cluster);

		if (r != 1)
			return r == 0 ? 0 : -1;
	}
	return -1;
}

/* Fill directory entry e for a new file. Times and dates stay zero: there is no clock
 * yet to take them from. */
static void make_entry(u8 *e, const u8 *name, u32 first, u32 size)
{
	memset(e, 0, DIR_ENTRY_SIZE);
	memcpy(e, name, DIR_NAME_LEN);
	e[DIR_ATTR] = ATTR_ARCHIVE;
	for (u32 i = 0; i < 2; i++) {
		e[DIR_FST_CLUS_HI + i] = (u8)(first >> (16 + 8 * i));
		e[DIR_FST_CLUS_LO + i] = (u8)(first >> (8 * i));
	}
	for (u32 i = 0; i < 4; i++)
		e[DIR_FILE_SIZE + i] = (u8)(size >> (8 * i));
}

/*
 * Put entry e into the root directory at *slot. Taking the end mark's place moves the
 * mark to the next entry: the rest of the sector is cleared in the same write, and if
 * the slot is a sector's last entry the next sector is cleared first. A full directory
 * gets a new, cleared cluster holding the entry, which is linked to the directory's end
 * only once it is written: one FAT write makes the entry appear.
 * Returns 0; -1 if it failed before the write that makes the entry appear (nothing
 * refers to the file's chain); -2 if that write itself failed, so the entry may be
 * there (in the first FAT copy, which is the one read) and its chain must be kept.
 */
static int put_entry(struct fat32 *fs, struct dir_slot *slot, const u8 *e)
{
	if (!slot->sector) {
		u32 c;

		if (fat32_alloc_chain(fs, 1, &c) != 0)
			return -1;
		for (u32 s = 0; s < fs->sec_per_clus; s++) {
			memset(fs->buf, 0, FAT32_SECTOR_SIZE);
			if (s == 0)
				memcpy(fs->buf, e, DIR_ENTRY_SIZE);
			if (store(fs, cluster_sector(fs, c) + s) != 0)
				goto undo;
		}
		return fat_set(fs, slot->last, c) == 0 ? 0 : -2;
	undo:
		(void)fat32_free_chain(fs, c);
		return -1;
	}
	if (slot->at_end && slot->off == FAT32_SECTOR_SIZE - DIR_ENTRY_SIZE) {
		u64 next = slot->sector + 1;
		u32 c = slot->last;

		/* The next sector of the directory: in this cluster, or the first of the
		 * next one (if the chain goes on). */
		if (next == cluster_sector(fs, c) + fs->sec_per_clus) {
			int r = next_cluster(fs, c, &c);

			next = r == 1 ? cluster_sector(fs, c) : 0;
			if (r < 0)
				return -1;
		}
		if (next) {
			if (load(fs, next) != 0)
				return -1;
			if (fs->buf[0] != DIR_END) {
				memset(fs->buf, 0, FAT32_SECTOR_SIZE);
				if (store(fs, next) != 0)
					return -1;
			}
		}
	}
	if (load(fs, slot->sector) != 0)
		return -1;
	if (slot->at_end)
		memset(fs->buf + slot->off, 0, FAT32_SECTOR_SIZE - slot->off);
	memcpy(fs->buf + slot->off, e, DIR_ENTRY_SIZE);
	return store(fs, slot->sector) == 0 ? 0 : -2;
}

int fat32_create(struct fat32 *fs, const char *name, const void *data, u32 len,
		 struct fat32_file *out)
{
	u32 cluster_bytes = fs->sec_per_clus * FAT32_SECTOR_SIZE;
	u32 count = len / cluster_bytes + (len % cluster_bytes != 0);
	u8 want[DIR_NAME_LEN], e[DIR_ENTRY_SIZE];
	struct dir_slot slot = {0};
	u32 first = 0;

	if (fs->dev->read_only || short_name(name, want) != 0 || count > FAT32_ALLOC_MAX ||
	    (len && !data) || root_slot(fs, want, &slot) != 0)
		return -1;
	/* The data and its chain first: until the entry is written they are lost space. */
	if (count &&
	    (fat32_alloc_chain(fs, count, &first) != 0 || write_chain(fs, first, data, len) != 0))
		goto undo;
	make_entry(e, want, first, len);

	int r = put_entry(fs, &slot, e);

	if (r == -2)
		return -1; /* the entry may refer to the chain: it stays */
	if (r != 0)
		goto undo;
	if (out)
		entry_file(e, out);
	(void)fat32_sync(fs); /* a failure leaves the count unknown: still correct */
	return 0;
undo:
	if (first)
		(void)fat32_free_chain(fs, first);
	return -1;
}

/* Writing, part 2b: changing and extending files. */

/*
 * Write the bytes of [from, to) of a file (byte positions in it) that fall in cluster
 * number idx of its chain, cluster c, from data (which holds the file's bytes from
 * position base on). A sector only partly written is read first.
 */
static int write_in_cluster(struct fat32 *fs, u32 c, u32 idx, u32 from, u32 to, const u8 *data,
			    u32 base)
{
	u32 cluster_bytes = fs->sec_per_clus * FAT32_SECTOR_SIZE;
	u64 start = (u64)idx * cluster_bytes;

	for (u32 s = 0; s < fs->sec_per_clus; s++) {
		u64 lo = start + (u64)s * FAT32_SECTOR_SIZE, hi = lo + FAT32_SECTOR_SIZE;
		u64 a = lo > from ? lo : from, b = hi < to ? hi : to;
		u64 sector = cluster_sector(fs, c) + s;

		if (a >= b)
			continue;
		if (b - a < FAT32_SECTOR_SIZE && load(fs, sector) != 0)
			return -1;
		memcpy(fs->buf + (a - lo), data + (a - base), (usize)(b - a));
		if (store(fs, sector) != 0)
			return -1;
	}
	return 0;
}

int fat32_write(struct fat32 *fs, const char *name, u32 offset, const void *data, u32 len,
		struct fat32_file *out)
{
	u32 cluster_bytes = fs->sec_per_clus * FAT32_SECTOR_SIZE;
	u8 want[DIR_NAME_LEN], e[DIR_ENTRY_SIZE];
	u64 at[2] = {0, 0}, end = (u64)offset + len;
	u32 have, need, extra, first_new = 0, last = 0;
	const u8 *src = data;
	struct fat32_file f;

	if (fs->dev->read_only || short_name(name, want) != 0 || (len && !data) ||
	    root_entry(fs, want, 0, e, at) != 0)
		return -1;
	entry_file(e, &f);
	/* No holes, no directories, and an empty file has no chain ("FAT Directory
	 * Structure"); anything else is a damaged entry. */
	if (f.directory || offset > f.size || end > 0xffffffffu ||
	    (f.size == 0) != (f.first_cluster == 0))
		return -1;
	if (len == 0)
		goto done;

	have = f.size / cluster_bytes + (f.size % cluster_bytes != 0);
	need = (u32)(end / cluster_bytes + (end % cluster_bytes != 0));
	extra = need > have ? need - have : 0;
	if (extra > FAT32_ALLOC_MAX)
		return -1;
	/* 1. New clusters with their data, not yet part of the file. */
	if (extra && (fat32_alloc_chain(fs, extra, &first_new) != 0 ||
		      write_chain(fs, first_new, src + ((u64)have * cluster_bytes - offset),
				  (u32)(end - (u64)have * cluster_bytes)) != 0))
		goto undo;
	/* 2. The bytes in clusters the file has: in place (old bytes are replaced as they
	 * are written), and in the unused end of its last cluster (not part of the file
	 * until its size grows). The chain must be as long as the size says. */
	if (have) {
		u32 c = f.first_cluster,
		    upto = end < (u64)have * cluster_bytes ? (u32)end : have * cluster_bytes;

		if (!cluster_valid(fs, c))
			goto undo;
		for (u32 idx = 0; idx < have; idx++) {
			if (write_in_cluster(fs, c, idx, offset, upto, src, offset) != 0)
				goto undo;
			last = c;
			if (idx + 1 < have && next_cluster(fs, c, &c) != 1)
				goto undo;
		}
	}
	/* 3. The new clusters joined to the file's chain: past its size, so its contents
	 * do not change yet. If this write fails the link may be in place: keep them. */
	if (extra && have && fat_set(fs, last, first_new) != 0)
		return -1;
	/* 4. The new size (and the first cluster of a file that was empty) in one sector
	 * write: the file grows at once. */
	if (end > f.size) {
		if (!have)
			f.first_cluster = first_new;
		f.size = (u32)end;
		if (load(fs, at[0]) != 0)
			goto fail;
		/* Keep the entry's other fields (attributes, times) as they are. */
		memcpy(e, fs->buf + at[1], DIR_ENTRY_SIZE);
		for (u32 i = 0; i < 2; i++) {
			e[DIR_FST_CLUS_HI + i] = (u8)(f.first_cluster >> (16 + 8 * i));
			e[DIR_FST_CLUS_LO + i] = (u8)(f.first_cluster >> (8 * i));
		}
		for (u32 i = 0; i < 4; i++)
			e[DIR_FILE_SIZE + i] = (u8)(f.size >> (8 * i));
		memcpy(fs->buf + at[1], e, DIR_ENTRY_SIZE);
		if (store(fs, at[0]) != 0)
			goto fail;
	}
done:
	if (out)
		*out = f;
	(void)fat32_sync(fs);
	return 0;
undo:
	if (first_new)
		(void)fat32_free_chain(fs, first_new);
	return -1;
fail:
	/* The new clusters stay: they may be linked to the file's chain (past its size),
	 * or a failed entry write may have reached the disk. Lost space at worst. */
	return -1;
}

/* Writing, part 3a: deleting files. */

#define LFN_ORDINAL_MASK 0x3fu /* a long-name part's number ("Long File Name Implementation") */

/*
 * Whether the directory whose chain starts at first holds nothing but "." and "..":
 * 1 if empty, 0 if not, -1 on a read error or a damaged chain.
 */
static int dir_empty(struct fat32 *fs, u32 first)
{
	const u8 *dot = (const u8 *)".          ", *dotdot = (const u8 *)"..         ";
	u32 cluster = first;

	for (u32 walked = 0; walked < fs->clusters; walked++) {
		for (u32 s = 0; s < fs->sec_per_clus; s++) {
			if (load(fs, cluster_sector(fs, cluster) + s) != 0)
				return -1;
			for (u32 off = 0; off < FAT32_SECTOR_SIZE; off += DIR_ENTRY_SIZE) {
				const u8 *e = fs->buf + off;

				if (e[0] == DIR_END)
					return 1;
				/* Long-name parts belong to a short entry, which is what counts. */
				if (e[0] == DIR_FREE ||
				    (e[DIR_ATTR] & ATTR_LONG_NAME_MASK) == ATTR_LONG_NAME)
					continue;
				if (!(e[DIR_ATTR] & ATTR_DIRECTORY) ||
				    (!name_equal(e, dot) && !name_equal(e, dotdot)))
					return 0;
			}
		}
		int r = next_cluster(fs, cluster, &cluster);

		if (r != 1)
			return r == 0 ? 1 : -1;
	}
	return -1;
}

/*
 * Remove the root directory's entry name: a file, or if directory is set an empty
 * directory. The entry goes first, in one sector write, with the long-name parts just
 * before it in the same sector (parts in an earlier sector are left: their checksum no
 * longer matches any short name there, so readers skip them). Then nothing refers to
 * the chain, and freeing it can fail part-way leaving only lost space.
 */
static int remove_entry(struct fat32 *fs, const char *name, bool directory)
{
	u8 want[DIR_NAME_LEN], e[DIR_ENTRY_SIZE];
	u64 at[2] = {0, 0};
	struct fat32_file f;

	if (fs->dev->read_only || short_name(name, want) != 0 ||
	    root_entry(fs, want, 0, e, at) != 0)
		return -1;
	entry_file(e, &f);
	if (f.directory != directory || (f.first_cluster && !cluster_valid(fs, f.first_cluster)) ||
	    f.first_cluster == fs->root_cluster)
		return -1;
	/* A file has a chain exactly when it has data; a directory always has one (its
	 * size field stays 0, "FAT Directory Structure"). */
	if (directory ? f.first_cluster == 0 || dir_empty(fs, f.first_cluster) != 1
		      : (f.size == 0) != (f.first_cluster == 0))
		return -1;
	if (load(fs, at[0]) != 0)
		return -1;
	fs->buf[at[1]] = DIR_FREE;
	for (u32 off = (u32)at[1]; off >= DIR_ENTRY_SIZE; off -= DIR_ENTRY_SIZE) {
		u8 *p = fs->buf + off - DIR_ENTRY_SIZE;

		if ((p[DIR_ATTR] & ATTR_LONG_NAME_MASK) != ATTR_LONG_NAME || p[0] == DIR_FREE ||
		    (p[0] & LFN_ORDINAL_MASK) == 0)
			break;
		p[0] = DIR_FREE;
	}
	if (store(fs, at[0]) != 0)
		return -1;
	if (f.first_cluster && fat32_free_chain(fs, f.first_cluster) < 0)
		return -1;
	(void)fat32_sync(fs);
	return 0;
}

int fat32_delete(struct fat32 *fs, const char *name)
{
	return remove_entry(fs, name, false);
}

/* Writing, part 3b: directories. */

int fat32_rmdir(struct fat32 *fs, const char *name)
{
	return remove_entry(fs, name, true);
}

int fat32_mkdir(struct fat32 *fs, const char *name, struct fat32_file *out)
{
	u8 want[DIR_NAME_LEN], e[DIR_ENTRY_SIZE];
	struct dir_slot slot = {0};
	u32 c = 0;

	if (fs->dev->read_only || short_name(name, want) != 0 || root_slot(fs, want, &slot) != 0 ||
	    fat32_alloc_chain(fs, 1, &c) != 0)
		return -1;
	/* The new directory's cluster first: "." (itself) and ".." (its parent; 0 stands
	 * for the root directory, "FAT Directory Structure"), the rest cleared. */
	for (u32 s = 0; s < fs->sec_per_clus; s++) {
		memset(fs->buf, 0, FAT32_SECTOR_SIZE);
		if (s == 0) {
			make_entry(fs->buf, (const u8 *)".          ", c, 0);
			make_entry(fs->buf + DIR_ENTRY_SIZE, (const u8 *)"..         ", 0, 0);
			fs->buf[DIR_ATTR] = ATTR_DIRECTORY;
			fs->buf[DIR_ENTRY_SIZE + DIR_ATTR] = ATTR_DIRECTORY;
		}
		if (store(fs, cluster_sector(fs, c) + s) != 0)
			goto undo;
	}
	/* Then its entry in the root directory, which makes it appear. */
	make_entry(e, want, c, 0);
	e[DIR_ATTR] = ATTR_DIRECTORY;

	int r = put_entry(fs, &slot, e);

	if (r == -2)
		return -1; /* the entry may refer to the cluster: it stays */
	if (r != 0)
		goto undo;
	if (out)
		entry_file(e, out);
	(void)fat32_sync(fs);
	return 0;
undo:
	(void)fat32_free_chain(fs, c);
	return -1;
}
