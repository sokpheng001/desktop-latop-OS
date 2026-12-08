/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * GUID Partition Table reader (kernel/gpt.c). Each partition found becomes a block
 * device of its own, a window onto its disk that cannot reach outside the partition.
 */

#ifndef OS001_GPT_H
#define OS001_GPT_H

#include "block.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Most partitions taken from one disk; further ones are ignored. */
#define GPT_MAX_PARTS	4
/* Most partition entries a table may have (UEFI's minimum array holds 128). */
#define GPT_MAX_ENTRIES 256u

#define GPT_GUID_LEN 16u

struct gpt_part {
	struct block_dev blk; /* the partition as a block device (sector 0 = its first) */
	const struct block_dev *disk;
	u64 first;	       /* its first sector on the disk */
	u32 entry;	       /* its entry number in the table, from 1 */
	char name[16];	       /* the disk's name, "p" and the entry number: "ahci0p1" */
	u8 guid[GPT_GUID_LEN]; /* its unique partition GUID, as stored on the disk */
};

/*
 * Read the partition table of disk (the primary one, or the backup at the end of the
 * disk if the primary is damaged) and fill parts with up to max partitions in table
 * order. The table is untrusted: its checksums, sizes and every partition's range are
 * checked, and any error rejects the whole table. Returns the number of partitions, or
 * -1 if the disk has no valid GPT. *backup tells whether the backup table was used.
 */
int gpt_scan(const struct block_dev *disk, struct gpt_part *parts, int max, bool *backup);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_GPT_H */
