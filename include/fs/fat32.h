/*
 * Project: OS-001
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * FAT32 file system: mount a volume on a block device, find, read and create files in
 * the root directory by their 8.3 names, and allocate and free cluster chains.
 */

#ifndef OS001_FS_FAT32_H
#define OS001_FS_FAT32_H

#include "block.h"
#include "compiler.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* The only sector size supported: the one every disk driver here uses. */
#define FAT32_SECTOR_SIZE 512u

/* Volume label: 11 characters, trailing spaces removed, plus the terminating NUL. */
#define FAT32_LABEL_SIZE 12u

/* struct fat32's free_count (and the FSInfo free count on the disk) when not known. */
#define FAT32_FREE_UNKNOWN 0xffffffffu

/* struct fat32's cached field when its buffer holds no sector. */
#define FAT32_NO_SECTOR (~(u64)0)

/* A mounted volume. All fields are set by fat32_mount. */
struct fat32 {
	const struct block_dev *dev;
	u32 sec_per_clus;  /* sectors per cluster (a power of two) */
	u32 fat_start;	   /* first sector of the first FAT */
	u32 data_start;	   /* first sector of cluster 2 */
	u32 clusters;	   /* data clusters: valid numbers are 2 .. clusters + 1 */
	u32 root_cluster;  /* first cluster of the root directory */
	u32 fat_size;	   /* sectors in each FAT */
	u32 fats;	   /* copies of the FAT, all kept the same when writing */
	u32 next_free;	   /* where the search for a free cluster starts (a hint) */
	u32 fsinfo;	   /* sector of the FSInfo hints, or 0 if the volume has none */
	u32 free_count;	   /* free clusters, or FAT32_FREE_UNKNOWN (a hint) */
	bool fsinfo_dirty; /* the FAT changed since the hints were last written */
	char label[FAT32_LABEL_SIZE];
	u64 cached; /* sector held in buf, or FAT32_NO_SECTOR */
	u8 buf[FAT32_SECTOR_SIZE] ATTR_ALIGNED(16);
};

/* A file found by fat32_find. */
struct fat32_file {
	u32 first_cluster; /* 0 for an empty file */
	u32 size;	   /* bytes */
	bool directory;
};

/*
 * Check the FAT32 boot sector on dev and fill in *fs. Returns 0, or -1 if the device
 * cannot be read or does not hold a valid FAT32 volume of FAT32_SECTOR_SIZE sectors.
 */
int fat32_mount(struct fat32 *fs, const struct block_dev *dev);

/*
 * Look up name ("HELLO.TXT", any letter case) in the root directory. Returns 0 and
 * fills *out, or -1 if the name is not a valid 8.3 name, is not there, or the
 * directory cannot be read.
 */
int fat32_find(struct fat32 *fs, const char *name, struct fat32_file *out);

/* "NAME.EXT" plus the terminating NUL. */
#define FAT32_NAME_SIZE 13u

/*
 * The index-th file or directory in the root directory (0 is the first), in directory
 * order. Returns 0 and fills name ("HELLO.TXT") and *out, 1 if the directory has no
 * more entries, or -1 if it cannot be read.
 */
int fat32_readdir(struct fat32 *fs, u32 index, char name[FAT32_NAME_SIZE], struct fat32_file *out);

/*
 * Copy up to len bytes of file f starting at byte offset into buf. Returns the number
 * of bytes copied (0 at or past the end of the file), or -1 if the file's cluster
 * chain is damaged or the device reports an error.
 */
long fat32_read(struct fat32 *fs, const struct fat32_file *f, u32 offset, void *buf, u32 len);

/* Most clusters one fat32_alloc_chain call takes (64 MiB with 32 KiB clusters). */
#define FAT32_ALLOC_MAX 2048u

/*
 * Writing, part 1: cluster chains. Take count (1 to FAT32_ALLOC_MAX) free clusters and
 * link them into a chain ending with an end-of-chain mark, in every FAT copy; the first
 * goes to *first. Nothing is written unless enough clusters are free. Each cluster is
 * marked as the chain's end before the one before it is linked to it, so a write that
 * fails (or a power cut) part-way leaves a shorter, properly ended chain that nothing
 * refers to yet: lost space at worst, never two files sharing a cluster. The data is not
 * cleared. Returns 0, or -1 (volume full, read-only device, write error).
 */
int fat32_alloc_chain(struct fat32 *fs, u32 count, u32 *first);

/*
 * Free the chain starting at first (never the root directory's), in every FAT copy,
 * from its start. A failure part-way leaves the rest of the chain as lost space.
 * Returns the number of clusters freed, or -1 if first is not a valid cluster, the
 * chain leaves the volume or loops (what was walked is freed), or a write fails.
 */
long fat32_free_chain(struct fat32 *fs, u32 first);

/*
 * Writing, part 2: create the file name (an 8.3 name not yet in the root directory)
 * holding len bytes of data (at most FAT32_ALLOC_MAX clusters; data may be NULL when
 * len is 0). The data and its cluster chain are written first, then the directory
 * entry that refers to them, in one sector write; a full root directory grows by a
 * cluster. A failure (or a power cut) before that write leaves at most lost space,
 * never a file with wrong contents. Fills *out if it is not NULL. Returns 0, or -1
 * (bad or taken name, volume full, read-only device, write error).
 */
int fat32_create(struct fat32 *fs, const char *name, const void *data, u32 len,
		 struct fat32_file *out);

/*
 * Writing, part 2b: write len bytes of data into the existing file name at byte offset
 * (at most its size: no holes), replacing what is there and growing the file past its
 * end (by at most FAT32_ALLOC_MAX clusters). Growth is ordered so a failure (or power
 * cut) leaves the file at its old size with its old bytes outside the written range:
 * new clusters get their data first, then are joined to the chain past the file's
 * size, and the size (in its one directory entry sector) is written last. Bytes
 * replaced in place are not atomic: each sector is either old or new. Fills *out with
 * the file as it is now if it is not NULL. Returns 0, or -1 (no such file, a
 * directory, offset past the end, a damaged chain, volume full, read-only, write error).
 */
int fat32_write(struct fat32 *fs, const char *name, u32 offset, const void *data, u32 len,
		struct fat32_file *out);

/*
 * Writing, part 3a: delete the file name from the root directory (not a directory).
 * Its directory entry (and any long-name parts just before it in the same sector) is
 * marked free first, in one sector write, then its chain is freed: a failure or power
 * cut leaves the file whole or gone, with lost space at worst. Returns 0, or -1 (no
 * such file, a directory, a damaged entry, read-only device, write error; after the
 * entry is gone, -1 means part of its chain is left as lost space).
 */
int fat32_delete(struct fat32 *fs, const char *name);

/*
 * Writing, part 3b: directories in the root directory. fat32_mkdir creates the
 * directory name: its cluster, holding "." and "..", is written before its entry, so a
 * failure (or power cut) leaves it whole or absent. fat32_rmdir removes the directory
 * name if it holds nothing but "." and "..": the entry first, then its chain, as
 * fat32_delete does for files. Both return 0, or -1 (bad or taken name, not empty, not
 * a directory, damaged entry, volume full, read-only device, write error).
 */
int fat32_mkdir(struct fat32 *fs, const char *name, struct fat32_file *out);
int fat32_rmdir(struct fat32 *fs, const char *name);

/*
 * Writing, part 3c: the FSInfo hints (free cluster count, where to look for a free
 * cluster). fat32_mount takes them if the FSInfo sector is valid and they are in range;
 * they are never trusted for anything but speed. Before the first FAT change the count
 * on the disk is set to unknown, so a power cut leaves no wrong count behind; this call
 * writes the real one again. fat32_create, fat32_write, fat32_delete, fat32_mkdir and
 * fat32_rmdir call it when they succeed; after fat32_alloc_chain or fat32_free_chain
 * the caller does. Returns 0, or -1 if the write fails (the count then stays unknown).
 */
int fat32_sync(struct fat32 *fs);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_FS_FAT32_H */
