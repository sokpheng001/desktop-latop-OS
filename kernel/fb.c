/*
 * Project: Wyrm OS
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
