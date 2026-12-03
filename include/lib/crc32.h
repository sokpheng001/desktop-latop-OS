/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * CRC-32 (lib/crc32.c), as GPT partition tables use it to detect damaged headers. Not a
 * security check: anyone can compute it, so it only catches accidental damage.
 */

#ifndef OS001_LIB_CRC32_H
#define OS001_LIB_CRC32_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Start value for crc32_update; crc32_final turns the running value into the CRC. */
#define CRC32_INIT 0xffffffffu

u32 crc32_update(u32 crc, const void *data, usize len);

static inline u32 crc32_final(u32 crc)
{
	return ~crc;
}

/* The CRC-32 of len bytes. */
static inline u32 crc32(const void *data, usize len)
{
	return crc32_final(crc32_update(CRC32_INIT, data, len));
}

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_CRC32_H */
