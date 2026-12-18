/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Back buffer for the screen: everything is drawn into ordinary memory first, the
 * rectangles that changed are noted, and only those are copied to the screen. Screen
 * memory is uncached and slow; the copy is the only time it is written.
 *
 * One overlay (the mouse pointer) can float above the picture: it is added only while
 * copying, never drawn into the back buffer, so what lies under it is always there and
 * comes back on the screen when the overlay moves away.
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
	const struct gfx_surface *over; /* the overlay's picture, or NULL */
	u32 over_key;			/* its pixels of this color are left out */
	s32 over_x, over_y;		/* its top-left pixel on the screen */
	bool over_shown;
};

/*
 * Use pixels (screen->width * screen->height 32-bit pixels) as the back buffer of
 * screen. Returns false if the screen's size is not usable. Nothing is dirty yet.
 */
bool backbuf_init(struct backbuf *b, const struct fb *screen, u32 *pixels);

/* Note that the pixels in r (cut to the screen) changed in the back buffer. */
void backbuf_damage(struct backbuf *b, u32 x, u32 y, u32 w, u32 h);

/*
 * Float img above the picture, its pixels equal to key left out; img stays hidden until
 * backbuf_move_overlay. img must stay valid; NULL takes the overlay away. Returns false
 * (and changes nothing) if img is larger than GFX_COORD_MAX on a side.
 */
bool backbuf_set_overlay(struct backbuf *b, const struct gfx_surface *img, u32 key);

/* Show the overlay with its top-left pixel at x, y (it may stick out past any edge),
 * noting the old and the new place as changed. */
void backbuf_move_overlay(struct backbuf *b, s32 x, s32 y);

/* Copy every changed rectangle to the screen, with the overlay on top, and forget
 * them. Returns the pixels copied. */
u64 backbuf_present(struct backbuf *b);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_BACKBUF_H */
