/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Framebuffer: a screen the kernel draws on directly, whatever device provides it
 * (QEMU ramfb on virt, the firmware's framebuffer on the Pi and on UEFI PCs later).
 */

#ifndef OS001_FB_H
#define OS001_FB_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Bytes per pixel. Pixels are 32-bit 0x00RRGGBB values (XRGB8888). */
#define FB_BYTES_PER_PIXEL 4u

/* Colors in that format. */
#define FB_BLACK   0x000000u
#define FB_WHITE   0xffffffu
#define FB_RED	   0xff0000u
#define FB_GREEN   0x00ff00u
#define FB_BLUE	   0x0000ffu
#define FB_YELLOW  0xffff00u
#define FB_CYAN	   0x00ffffu
#define FB_MAGENTA 0xff00ffu

/* Vertical bars in the boot test pattern, left to right: white, yellow, cyan, green,
 * magenta, red, blue, black (each width / FB_PATTERN_BARS pixels wide). */
#define FB_PATTERN_BARS 8u

struct fb {
	uptr base;  /* first pixel, top left; a kernel address */
	u32 width;  /* pixels */
	u32 height; /* pixels */
	u32 stride; /* bytes from one row to the next */
};

/* Make fb the screen (the structure must stay valid). */
void fb_register(const struct fb *fb);

/* The screen, or NULL if the board has none. */
const struct fb *fb_get(void);

/* Fill a rectangle with color; parts outside the screen are left out. */
void fb_fill_rect(const struct fb *fb, u32 x, u32 y, u32 w, u32 h, u32 color);

/* Draw the boot test pattern (FB_PATTERN_BARS colored bars across the screen). */
void fb_draw_test_pattern(const struct fb *fb);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_FB_H */
