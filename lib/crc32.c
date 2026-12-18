/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * CRC-32 as the UEFI Specification 2.10 (appendix F) uses it for GPT: the ISO 3309 /
 * IEEE 802.3 polynomial 0x04c11db7, processed least significant bit first (so reflected,
 * 0xedb88320), starting from and finished with all ones. Bit by bit, without a table.
 */

#include "lib/crc32.h"

#define CRC32_POLY_REFLECTED 0xedb88320u

u32 crc32_update(u32 crc, const void *data, usize len)
{
	const u8 *p = data;

	for (usize i = 0; i < len; i++) {
		crc ^= p[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (CRC32_POLY_REFLECTED & (0u - (crc & 1u)));
	}
	return crc;
}
