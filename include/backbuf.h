/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Back buffer for the screen: everything is drawn into ordinary memory first, the
 * rectangles that changed are noted, and only those are copied to the screen. Screen
 * memory is uncached and slow; the copy is the only time it is written.
 */

#ifndef WYRM_BACKBUF_H
#define WYRM_BACKBUF_H

#include "fb.h"
#include "lib/gfx.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Changed rectangles kept before they are merged into one that covers them all. */
#define BACKBUF_DIRTY_MAX 16u

struct backbuf {
	const struct fb *screen; /* where present() copies to */
	struct fb back;		 /* the buffer in memory, the same size as the screen */
	struct gfx_rect dirty[BACKBUF_DIRTY_MAX];
	u32 ndirty;
};

/*
 * Use pixels (screen->width * screen->height 32-bit pixels) as the back buffer of
 * screen. Returns false if the screen's size is not usable. Nothing is dirty yet.
 */
bool backbuf_init(struct backbuf *b, const struct fb *screen, u32 *pixels);

/* Note that the pixels in r (cut to the screen) changed in the back buffer. */
void backbuf_damage(struct backbuf *b, u32 x, u32 y, u32 w, u32 h);

/* Copy every changed rectangle to the screen and forget them. Returns the pixels
 * copied. */
u64 backbuf_present(struct backbuf *b);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_BACKBUF_H */
