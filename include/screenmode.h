/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Choosing the screen mode at boot (boot/uefi/screenmode.c): the display's own size is
 * read from its EDID, and the firmware mode of exactly that size is chosen, so the
 * picture is sharp instead of scaled. Pure functions, tested on the host.
 */

#ifndef WYRM_SCREENMODE_H
#define WYRM_SCREENMODE_H

#include "types.h"

#ifndef __ASSEMBLY__

/* The EDID base block (VESA E-EDID 1.4): 128 bytes; extension blocks may follow. */
#define SCREENMODE_EDID_BLOCK 128u

/* Largest mode chosen: 3840x2160 pixels. A larger display keeps the firmware's mode,
 * as a bigger screen would cost the back buffer more memory than it is worth. */
#define SCREENMODE_MAX_PIXELS (3840u * 2160u)

/* No mode chosen: keep the one the firmware set. */
#define SCREENMODE_KEEP 0xffffffffu

/* One mode the firmware offers: its size and whether it is a 32-bit linear framebuffer
 * the kernel can draw on. */
struct screenmode {
	u32 width, height;
	bool usable;
};

/*
 * The display's preferred size from EDID (the first detailed timing descriptor, which
 * E-EDID 1.4 makes the preferred timing): true and *w, *h set if edid holds at least a
 * valid base block (header, checksum) with such a descriptor. len is the bytes at edid.
 */
bool screenmode_edid_size(const u8 *edid, u32 len, u32 *w, u32 *h);

/*
 * Which of the n modes to use for a display whose own size is w x h (0 x 0: unknown):
 * the first usable mode of exactly that size, if it has at most SCREENMODE_MAX_PIXELS;
 * otherwise SCREENMODE_KEEP. current is the firmware's mode: also SCREENMODE_KEEP if it
 * already is the one.
 */
u32 screenmode_pick(const struct screenmode *modes, u32 n, u32 current, u32 w, u32 h);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_SCREENMODE_H */
