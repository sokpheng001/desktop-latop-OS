/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * The mouse pointer's picture (lib/cursor.c): an arrow, white with a black outline, its
 * tip (the point that clicks) at the top-left pixel.
 */

#ifndef WYRM_LIB_CURSOR_H
#define WYRM_LIB_CURSOR_H

#include "lib/gfx.h"
#include "types.h"

#ifndef __ASSEMBLY__

#define CURSOR_W       12u
#define CURSOR_H       19u
#define CURSOR_OUTLINE 0x000000u
#define CURSOR_FILL    0xffffffu
/* Pixels of this color are not part of the arrow (drawing leaves them out). It is a
 * color the arrow never uses. */
#define CURSOR_KEY     0x00ff00ffu

/* The arrow as a surface; the same one on every call, built on the first. Callers on
 * one CPU only, the first before any other runs. */
const struct gfx_surface *cursor_arrow(void);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_LIB_CURSOR_H */
