/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * 2D drawing with clipping. Every call first cuts what it draws to the clip rectangle
 * and the surface, in 64-bit arithmetic so no coordinate or size can overflow, and only
 * then touches pixels. Lines follow J. E. Bresenham, "Algorithm for computer control of
 * a digital plotter", IBM Systems Journal 4(1), 1965: integer steps only.
 */

#include "lib/gfx.h"

bool gfx_rect_empty(struct gfx_rect r)
{
	return r.w <= 0 || r.h <= 0;
}

static s64 max64(s64 a, s64 b)
{
	return a > b ? a : b;
}

static s64 min64(s64 a, s64 b)
{
	return a < b ? a : b;
}

struct gfx_rect gfx_rect_intersect(struct gfx_rect a, struct gfx_rect b)
{
	struct gfx_rect r = {0, 0, 0, 0};

	if (gfx_rect_empty(a) || gfx_rect_empty(b))
		return r;

	s64 x0 = max64(a.x, b.x), y0 = max64(a.y, b.y);
	s64 x1 = min64((s64)a.x + a.w, (s64)b.x + b.w);
	s64 y1 = min64((s64)a.y + a.h, (s64)b.y + b.h);

	if (x1 <= x0 || y1 <= y0)
		return r;
	/* Inside a and b, so x0, y0 and the sizes fit in s32. */
	r.x = (s32)x0;
	r.y = (s32)y0;
	r.w = (s32)(x1 - x0);
	r.h = (s32)(y1 - y0);
	return r;
}

struct gfx_rect gfx_surface_rect(const struct gfx_surface *s)
{
	struct gfx_rect r = {0, 0, 0, 0};

	/* A surface wider or taller than s32 allows is treated as empty. */
	if (s->pixels && s->width <= (u32)GFX_COORD_MAX && s->height <= (u32)GFX_COORD_MAX &&
	    s->stride >= s->width) {
		r.w = (s32)s->width;
		r.h = (s32)s->height;
	}
	return r;
}

/* Where drawing on dst may go: clip cut to the surface. */
static struct gfx_rect limit(const struct gfx_surface *dst, struct gfx_rect clip)
{
	return gfx_rect_intersect(clip, gfx_surface_rect(dst));
}

static u32 *pixel_at(const struct gfx_surface *s, s32 x, s32 y)
{
	return s->pixels + (usize)y * s->stride + (usize)x;
}

void gfx_fill_rect(struct gfx_surface *dst, struct gfx_rect clip, struct gfx_rect r, u32 color)
{
	struct gfx_rect a = gfx_rect_intersect(r, limit(dst, clip));

	for (s32 y = 0; y < a.h; y++) {
		u32 *p = pixel_at(dst, a.x, a.y + y);

		for (s32 x = 0; x < a.w; x++)
			p[x] = color;
	}
}

static bool coord_ok(s32 v)
{
	return v >= -GFX_COORD_MAX && v <= GFX_COORD_MAX;
}

static bool inside(struct gfx_rect a, s32 x, s32 y)
{
	return x >= a.x && y >= a.y && (s64)x < (s64)a.x + a.w && (s64)y < (s64)a.y + a.h;
}

bool gfx_line(struct gfx_surface *dst, struct gfx_rect clip, s32 x0, s32 y0, s32 x1, s32 y1,
	      u32 color)
{
	if (!coord_ok(x0) || !coord_ok(y0) || !coord_ok(x1) || !coord_ok(y1))
		return false;

	struct gfx_rect a = limit(dst, clip);
	/* With coordinates in range, every difference and error term fits in s32. */
	s32 dx = x1 > x0 ? x1 - x0 : x0 - x1;
	s32 dy = y1 > y0 ? y0 - y1 : y1 - y0; /* zero or below */
	s32 sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
	s32 err = dx + dy;

	if (gfx_rect_empty(a))
		return true;
	for (;;) {
		if (inside(a, x0, y0))
			*pixel_at(dst, x0, y0) = color;
		if (x0 == x1 && y0 == y1)
			break;

		s32 e2 = 2 * err;

		if (e2 >= dy) {
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += sy;
		}
	}
	return true;
}

/*
 * The part of src_r (cut to src) that lands inside dst's limit when its top left is
 * put at (x, y). Sets *from to the matching top-left pixel in src; returns the
 * destination rectangle (empty if nothing lands).
 */
static struct gfx_rect blit_area(const struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y,
				 const struct gfx_surface *src, struct gfx_rect src_r,
				 struct gfx_rect *from)
{
	struct gfx_rect empty = {0, 0, 0, 0};
	struct gfx_rect s = gfx_rect_intersect(src_r, gfx_surface_rect(src));

	if (gfx_rect_empty(s))
		return empty;

	/* Where s lands, in 64 bits: src_r's top left goes to (x, y). */
	s64 ox = (s64)x - src_r.x, oy = (s64)y - src_r.y;
	s64 lx = s.x + ox, ly = s.y + oy;

	if (lx < -(s64)GFX_COORD_MAX * 2 || lx > (s64)GFX_COORD_MAX * 2 ||
	    ly < -(s64)GFX_COORD_MAX * 2 || ly > (s64)GFX_COORD_MAX * 2)
		return empty;

	struct gfx_rect land = {(s32)lx, (s32)ly, s.w, s.h};
	struct gfx_rect d = gfx_rect_intersect(land, limit(dst, clip));

	if (gfx_rect_empty(d))
		return empty;
	from->x = (s32)(d.x - ox);
	from->y = (s32)(d.y - oy);
	from->w = d.w;
	from->h = d.h;
	return d;
}

void gfx_blit(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y,
	      const struct gfx_surface *src, struct gfx_rect src_r)
{
	struct gfx_rect from = {0, 0, 0, 0};
	struct gfx_rect d = blit_area(dst, clip, x, y, src, src_r, &from);

	for (s32 row = 0; row < d.h; row++) {
		u32 *o = pixel_at(dst, d.x, d.y + row);
		const u32 *i = pixel_at(src, from.x, from.y + row);

		for (s32 col = 0; col < d.w; col++)
			o[col] = i[col];
	}
}

void gfx_blit_key(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y,
		  const struct gfx_surface *src, struct gfx_rect src_r, u32 key)
{
	struct gfx_rect from = {0, 0, 0, 0};
	struct gfx_rect d = blit_area(dst, clip, x, y, src, src_r, &from);

	for (s32 row = 0; row < d.h; row++) {
		u32 *o = pixel_at(dst, d.x, d.y + row);
		const u32 *i = pixel_at(src, from.x, from.y + row);

		for (s32 col = 0; col < d.w; col++)
			if (i[col] != key)
				o[col] = i[col];
	}
}
