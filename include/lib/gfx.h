/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * 2D drawing on a surface in memory (32-bit pixels, 0x00RRGGBB): filled rectangles,
 * lines and copies of other surfaces, every one kept inside a clip rectangle and the
 * surface, so no call can write outside them. The base of the desktop's drawing.
 */

#ifndef WYRM_LIB_GFX_H
#define WYRM_LIB_GFX_H

#include "lib/font.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Coordinates a line may use: -GFX_COORD_MAX..GFX_COORD_MAX on each axis. Anything
 * further out is refused, which also bounds the work one line can cause. */
#define GFX_COORD_MAX 32767

struct gfx_surface {
	u32 *pixels;	   /* row by row */
	u32 width, height; /* in pixels */
	u32 stride;	   /* pixels from one row to the next (at least width) */
};

/* A rectangle: x, y is its top-left pixel; w or h zero or below means empty. */
struct gfx_rect {
	s32 x, y;
	s32 w, h;
};

/* True if r holds no pixel. */
bool gfx_rect_empty(struct gfx_rect r);

/* The pixels in both a and b (empty if none). */
struct gfx_rect gfx_rect_intersect(struct gfx_rect a, struct gfx_rect b);

/* The whole surface as a rectangle. */
struct gfx_rect gfx_surface_rect(const struct gfx_surface *s);

/* Fill r with color, inside clip. */
void gfx_fill_rect(struct gfx_surface *dst, struct gfx_rect clip, struct gfx_rect r, u32 color);

/*
 * Draw a line from (x0, y0) to (x1, y1), both ends included, with Bresenham's
 * algorithm, inside clip. Returns false (drawing nothing) if a coordinate is beyond
 * GFX_COORD_MAX.
 */
bool gfx_line(struct gfx_surface *dst, struct gfx_rect clip, s32 x0, s32 y0, s32 x1, s32 y1,
	      u32 color);

/* Copy the part src_r of src (cut to src's size) so its top left lands at (x, y) in
 * dst, inside clip. dst and src must not overlap. */
void gfx_blit(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y,
	      const struct gfx_surface *src, struct gfx_rect src_r);

/* As gfx_blit, but pixels of src equal to key are left out (transparent), as for a
 * mouse pointer drawn over the screen. */
void gfx_blit_key(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y,
		  const struct gfx_surface *src, struct gfx_rect src_r, u32 key);

/* Largest text scale: each font pixel at most this many screen pixels wide and high. */
#define GFX_TEXT_SCALE_MAX 16u

/* Pixels from one character to the next at scale (the glyph and a one-pixel gap). */
#define GFX_TEXT_ADVANCE(scale) ((FONT_WIDTH + 1u) * (scale))

/*
 * Draw the len characters of s (lib/font.c, a box for those without a glyph) in color
 * with the first glyph's top-left pixel at (x, y), each font pixel a scale x scale
 * square, inside clip (lib/gfx_text.c). Only the glyphs' pixels are drawn; what lies
 * between them is left as it was. Returns false (drawing nothing) if scale is 0 or above
 * GFX_TEXT_SCALE_MAX. Characters wholly outside clip cost almost nothing, so len may be
 * large.
 */
bool gfx_text(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y, const char *s, usize len,
	      u32 scale, u32 color);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_LIB_GFX_H */
