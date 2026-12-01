/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Framebuffer drawing: plain stores into the pixel memory, clipped to the screen.
 */

#include "fb.h"

static const struct fb *screen;

void fb_register(const struct fb *fb)
{
	screen = fb;
}

const struct fb *fb_get(void)
{
	return screen;
}

void fb_fill_rect(const struct fb *fb, u32 x, u32 y, u32 w, u32 h, u32 color)
{
	if (x >= fb->width || y >= fb->height)
		return;
	if (w > fb->width - x)
		w = fb->width - x;
	if (h > fb->height - y)
		h = fb->height - y;
	for (u32 row = y; row < y + h; row++) {
		volatile u32 *p = (volatile u32 *)(fb->base + (uptr)row * fb->stride) + x;

		for (u32 i = 0; i < w; i++)
			p[i] = color;
	}
}

void fb_draw_test_pattern(const struct fb *fb)
{
	static const u32 bars[FB_PATTERN_BARS] = {FB_WHITE,   FB_YELLOW, FB_CYAN, FB_GREEN,
						  FB_MAGENTA, FB_RED,	 FB_BLUE, FB_BLACK};
	u32 bar_width = fb->width / FB_PATTERN_BARS;

	for (u32 i = 0; i < FB_PATTERN_BARS; i++) {
		/* The last bar also takes the pixels the division left over. */
		u32 w = i + 1 == FB_PATTERN_BARS ? fb->width - i * bar_width : bar_width;

		fb_fill_rect(fb, i * bar_width, 0, w, fb->height, bars[i]);
	}
}
