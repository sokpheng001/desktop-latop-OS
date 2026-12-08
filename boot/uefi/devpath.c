/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * UEFI device paths, from the UEFI Specification 2.10, chapter 10: a list of nodes, each
 * with a type, a subtype and its own length, ended by an end node. The hard drive media
 * node (10.3.5.1) names the partition a file system lives on.
 */

#include "arch/x86_64/devpath.h"

#define NODE_HEADER    4u
#define TYPE_MEDIA     0x04u
#define SUB_HARD_DRIVE 0x01u
#define TYPE_END       0x7fu
#define SUB_END_ENTIRE 0xffu
#define HD_LEN	       42u /* hard drive node: header, number, start, size, signature, ... */
#define HD_SIGNATURE   24u
#define HD_FORMAT      40u
#define HD_SIG_TYPE    41u
#define HD_FORMAT_GPT  0x02u
#define HD_SIG_GUID    0x02u

bool devpath_gpt_partition(const u8 *path, u32 max, u8 guid[16])
{
	bool found = false;

	if (max > DEVPATH_MAX_BYTES)
		max = DEVPATH_MAX_BYTES;
	for (u32 at = 0; at + NODE_HEADER <= max;) {
		const u8 *n = path + at;
		u32 len = (u32)n[2] | (u32)n[3] << 8;

		if (len < NODE_HEADER || len > max - at)
			return false; /* would loop forever, or reach past the path */
		if (n[0] == TYPE_END && n[1] == SUB_END_ENTIRE)
			return found;
		if (n[0] == TYPE_MEDIA && n[1] == SUB_HARD_DRIVE) {
			if (len < HD_LEN)
				return false;
			if (n[HD_FORMAT] == HD_FORMAT_GPT && n[HD_SIG_TYPE] == HD_SIG_GUID) {
				for (u32 i = 0; i < 16; i++)
					guid[i] = n[HD_SIGNATURE + i];
				found = true;
			}
		}
		at += len;
	}
	return false; /* no end node */
}
