/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Text on a drawing surface: the Wyrm OS font in any color, at any position and at an
 * integer scale, clipped like every other drawing call.
 */

#include "lib/gfx.h"

bool gfx_text(struct gfx_surface *dst, struct gfx_rect clip, s32 x, s32 y, const char *s, usize len,
	      u32 scale, u32 color)
{
	if (scale == 0 || scale > GFX_TEXT_SCALE_MAX)
		return false;

	struct gfx_rect area = gfx_rect_intersect(clip, gfx_surface_rect(dst));
	s64 glyph_w = (s64)FONT_WIDTH * scale, glyph_h = (s64)FONT_HEIGHT * scale;
	s64 advance = GFX_TEXT_ADVANCE(scale);

	/* Nothing to draw if every glyph lies above, below or right of the area. */
	if (gfx_rect_empty(area) || (s64)y + glyph_h <= area.y || y >= (s64)area.y + area.h ||
	    x >= (s64)area.x + area.w)
		return true;

	/* The first character that can reach the area (all before it end left of it). */
	usize first = 0;

	if ((s64)x + glyph_w <= area.x)
		first = (usize)(((s64)area.x - x - glyph_w) / advance + 1);
	for (usize i = first; i < len; i++) {
		/* Positions in 64 bits: x + i * advance may be far past the s32 range. Every
		 * glyph drawn starts within one glyph of the area, so its squares fit s32. */
		s64 gx = (s64)x + (s64)i * advance;

		if (gx >= (s64)area.x + area.w)
			break; /* this and every later glyph lie right of the area */
		for (u32 fy = 0; fy < FONT_HEIGHT; fy++)
			for (u32 fx = 0; fx < FONT_WIDTH; fx++)
				if (font_pixel(s[i], fx, fy)) {
					struct gfx_rect sq = {(s32)(gx + (s64)fx * scale),
							      (s32)((s64)y + (s64)fy * scale),
							      (s32)scale, (s32)scale};

					gfx_fill_rect(dst, area, sq, color);
				}
	}
	return true;
}
