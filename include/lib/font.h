/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The OS-001 bitmap font: our own 5x8 pixel glyphs for printable ASCII.
 */

#ifndef OS001_LIB_FONT_H
#define OS001_LIB_FONT_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Glyph size in pixels. Capitals and digits use rows 0-6 (row 6 is the baseline);
 * row 7 is for descenders (g, j, p, q, y, comma). */
#define FONT_WIDTH  5u
#define FONT_HEIGHT 8u

/* Characters with a glyph: ' ' to '~'. Anything else is drawn as a hollow box. */
#define FONT_FIRST 32
#define FONT_LAST  126

/* True if pixel (x, y) of character c's glyph is set (x < FONT_WIDTH, y < FONT_HEIGHT). */
bool font_pixel(char c, u32 x, u32 y);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_FONT_H */
