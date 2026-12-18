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
	b->over = NULL;
	b->over_shown = false;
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

/* Note r as changed, after cutting it to the screen (r may lie partly or wholly off it). */
static void damage_rect(struct backbuf *b, struct gfx_rect r)
{
	struct gfx_rect whole = {0, 0, (s32)b->back.width, (s32)b->back.height};

	r = gfx_rect_intersect(r, whole);
	if (!gfx_rect_empty(r))
		backbuf_damage(b, (u32)r.x, (u32)r.y, (u32)r.w, (u32)r.h);
}

/* Where the overlay is on the screen (empty when it is not shown). */
static struct gfx_rect overlay_rect(const struct backbuf *b)
{
	struct gfx_rect r = {0, 0, 0, 0};

	if (b->over && b->over_shown)
		r = (struct gfx_rect){b->over_x, b->over_y, (s32)b->over->width,
				      (s32)b->over->height};
	return r;
}

bool backbuf_set_overlay(struct backbuf *b, const struct gfx_surface *img, u32 key)
{
	if (img && (img->width > (u32)GFX_COORD_MAX || img->height > (u32)GFX_COORD_MAX ||
		    img->stride < img->width))
		return false;
	damage_rect(b, overlay_rect(b)); /* the old one disappears */
	b->over = img;
	b->over_key = key;
	b->over_shown = false;
	return true;
}

/* -GFX_COORD_MAX..GFX_COORD_MAX, so the overlay's far edge cannot overflow. */
static s32 coord(s32 v)
{
	return v < -GFX_COORD_MAX ? -GFX_COORD_MAX : v > GFX_COORD_MAX ? GFX_COORD_MAX : v;
}

void backbuf_move_overlay(struct backbuf *b, s32 x, s32 y)
{
	if (!b->over)
		return;
	x = coord(x);
	y = coord(y);
	if (b->over_shown && x == b->over_x && y == b->over_y)
		return;
	damage_rect(b, overlay_rect(b)); /* what was under it comes back */
	b->over_x = x;
	b->over_y = y;
	b->over_shown = true;
	damage_rect(b, overlay_rect(b));
}

u64 backbuf_present(struct backbuf *b)
{
	u64 copied = 0;
	struct gfx_rect over = overlay_rect(b);

	for (u32 i = 0; i < b->ndirty; i++) {
		struct gfx_rect r = b->dirty[i];
		struct gfx_rect o = gfx_rect_intersect(r, over); /* overlay pixels in r */

		for (s32 row = 0; row < r.h; row++) {
			s32 y = r.y + row;
			const u32 *from =
			    (const u32 *)(b->back.base + (usize)y * b->back.stride) + r.x;
			volatile u32 *to =
			    (volatile u32 *)(b->screen->base + (usize)y * b->screen->stride);

			for (s32 col = 0; col < r.w; col++)
				to[r.x + col] = from[col];
			if (gfx_rect_empty(o) || y < o.y || y >= o.y + o.h)
				continue;
			const u32 *img = b->over->pixels + (usize)(y - over.y) * b->over->stride;

			for (s32 x = o.x; x < o.x + o.w; x++) {
				u32 p = img[x - over.x];

				if (p != b->over_key)
					to[x] = p;
			}
		}
		copied += (u64)r.w * (u64)r.h;
	}
	b->ndirty = 0;
	return copied;
}
