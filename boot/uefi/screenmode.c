/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Screen mode choice from the display's EDID, written from VESA "Enhanced Extended
 * Display Identification Data Standard" (E-EDID) release A2 (EDID 1.4): section 3.1 (the
 * header), 3.10 (the 18-byte descriptors; the first is the preferred timing) and 3.11
 * (the checksum).
 */

#include "screenmode.h"

#define EDID_HEADER_LEN 8u
#define EDID_DTD1	54u /* the first 18-byte descriptor */
#define DTD_CLOCK_LO	0u  /* pixel clock in 10 kHz units; 0 means "not a timing" */
#define DTD_CLOCK_HI	1u
#define DTD_HACTIVE_LO	2u /* horizontal active pixels, low 8 bits */
#define DTD_HBOTH_HI	4u /* high 4 bits of active (bits 7-4) and blanking (3-0) */
#define DTD_VACTIVE_LO	5u /* vertical active lines, low 8 bits */
#define DTD_VBOTH_HI	7u /* high 4 bits of active (bits 7-4) and blanking (3-0) */

static const u8 edid_header[EDID_HEADER_LEN] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};

bool screenmode_edid_size(const u8 *edid, u32 len, u32 *w, u32 *h)
{
	u8 sum = 0;

	if (!edid || len < SCREENMODE_EDID_BLOCK)
		return false;
	for (u32 i = 0; i < EDID_HEADER_LEN; i++)
		if (edid[i] != edid_header[i])
			return false;
	for (u32 i = 0; i < SCREENMODE_EDID_BLOCK; i++)
		sum = (u8)(sum + edid[i]);
	if (sum != 0)
		return false; /* the 128 bytes must add up to 0 modulo 256 */

	const u8 *d = edid + EDID_DTD1;

	if (d[DTD_CLOCK_LO] == 0 && d[DTD_CLOCK_HI] == 0)
		return false; /* a display descriptor, not a timing */
	u32 hw = d[DTD_HACTIVE_LO] | (u32)(d[DTD_HBOTH_HI] & 0xf0u) << 4;
	u32 vh = d[DTD_VACTIVE_LO] | (u32)(d[DTD_VBOTH_HI] & 0xf0u) << 4;

	if (hw == 0 || vh == 0)
		return false;
	*w = hw;
	*h = vh;
	return true;
}

u32 screenmode_pick(const struct screenmode *modes, u32 n, u32 current, u32 w, u32 h)
{
	if (w == 0 || h == 0 || (u64)w * h > SCREENMODE_MAX_PIXELS)
		return SCREENMODE_KEEP;
	if (current < n && modes[current].usable && modes[current].width == w &&
	    modes[current].height == h)
		return SCREENMODE_KEEP; /* already the display's size */
	for (u32 i = 0; i < n; i++)
		if (modes[i].usable && modes[i].width == w && modes[i].height == h)
			return i;
	return SCREENMODE_KEEP;
}
