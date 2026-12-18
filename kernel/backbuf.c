/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Screen back buffer. Changed rectangles are kept in a short list; a new one inside an
 * old one is dropped, and when the list is full every rectangle is merged into the
 * smallest one covering them all, so the list never grows and nothing is ever missed
 * (some unchanged pixels are copied instead).
 */

#include "backbuf.h"

bool backbuf_init(struct backbuf *b, const struct fb *screen, u32 *pixels)
{
	if (!pixels || screen->width == 0 || screen->height == 0 ||
	    screen->width > (u32)GFX_COORD_MAX || screen->height > (u32)GFX_COORD_MAX ||
	    screen->stride / FB_BYTES_PER_PIXEL < screen->width)
		return false;
	b->screen = screen;
	b->back.base = (uptr)pixels;
	b->back.width = screen->width;
	b->back.height = screen->height;
	b->back.stride = screen->width * FB_BYTES_PER_PIXEL;
	b->ndirty = 0;
	return true;
}

static bool contains(struct gfx_rect outer, struct gfx_rect inner)
{
	return inner.x >= outer.x && inner.y >= outer.y &&
	       (s64)inner.x + inner.w <= (s64)outer.x + outer.w &&
	       (s64)inner.y + inner.h <= (s64)outer.y + outer.h;
}

static struct gfx_rect cover(struct gfx_rect a, struct gfx_rect b)
{
	s32 x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
	s32 x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
	s32 y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	struct gfx_rect r = {x0, y0, x1 - x0, y1 - y0};

	return r;
}

void backbuf_damage(struct backbuf *b, u32 x, u32 y, u32 w, u32 h)
{
	struct gfx_rect whole = {0, 0, (s32)b->back.width, (s32)b->back.height};

	/* Cut to the screen first; the screen is at most GFX_COORD_MAX wide and high. */
	if (x >= b->back.width || y >= b->back.height || w == 0 || h == 0)
		return;
	if (w > b->back.width - x)
		w = b->back.width - x;
	if (h > b->back.height - y)
		h = b->back.height - y;

	struct gfx_rect r = {(s32)x, (s32)y, (s32)w, (s32)h};

	for (u32 i = 0; i < b->ndirty; i++)
		if (contains(b->dirty[i], r))
			return;
	if (b->ndirty == BACKBUF_DIRTY_MAX) {
		struct gfx_rect all = r;

		for (u32 i = 0; i < b->ndirty; i++)
			all = cover(all, b->dirty[i]);
		b->dirty[0] = gfx_rect_intersect(all, whole);
		b->ndirty = 1;
		return;
	}
	b->dirty[b->ndirty++] = r;
}

u64 backbuf_present(struct backbuf *b)
{
	u64 copied = 0;

	for (u32 i = 0; i < b->ndirty; i++) {
		struct gfx_rect r = b->dirty[i];

		for (s32 row = 0; row < r.h; row++) {
			usize y = (usize)(r.y + row);
			const u32 *from = (const u32 *)(b->back.base + y * b->back.stride) + r.x;
			volatile u32 *to =
			    (volatile u32 *)(b->screen->base + y * b->screen->stride) + r.x;

			for (s32 col = 0; col < r.w; col++)
				to[col] = from[col];
		}
		copied += (u64)r.w * (u64)r.h;
	}
	b->ndirty = 0;
	return copied;
}
