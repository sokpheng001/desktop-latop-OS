/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Text console on a framebuffer: a grid of character cells drawn with the Wyrm OS font
 * (lib/font.h), with line wrap and scrolling.
 */

#ifndef WYRM_FBCON_H
#define WYRM_FBCON_H

#include "fb.h"
#include "lib/font.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Each font pixel is drawn as a FBCON_SCALE x FBCON_SCALE square. A cell is the glyph
 * plus one blank column on the right and one blank row above and below it. */
#define FBCON_SCALE  2u
#define FBCON_CELL_W ((FONT_WIDTH + 1u) * FBCON_SCALE)
#define FBCON_CELL_H ((FONT_HEIGHT + 2u) * FBCON_SCALE)

/* Colors: light gray text on a very dark blue background. */
#define FBCON_FG 0xd0d0d0u
#define FBCON_BG 0x000030u

/* Tab stops every FBCON_TAB columns. */
#define FBCON_TAB 8u

struct fbcon {
	const struct fb *fb;
	char *cells; /* cols * rows characters, row by row */
	u32 cols, rows;
	u32 cx, cy; /* cursor: where the next character goes */
	/* Told of every pixel rectangle the console changes (NULL: nobody to tell). */
	void (*damage)(void *ctx, u32 x, u32 y, u32 w, u32 h);
	void *damage_ctx;
};

/* Character cells a console on fb needs (cols * rows). */
usize fbcon_cells_needed(const struct fb *fb);

/*
 * Start a console on fb, keeping its text in cells (at least fbcon_cells_needed(fb)
 * characters). Clears the screen and puts the cursor at the top left. Returns false if
 * cells is too small or the screen cannot hold a single cell.
 */
bool fbcon_init(struct fbcon *con, const struct fb *fb, char *cells, usize ncells);

/*
 * Write c at the cursor. '\n' starts a new line, '\r' goes back to its start, '\t'
 * moves to the next tab stop, '\b' moves back one cell; other characters are drawn
 * (without a glyph: a box). A full line wraps; past the last line the text scrolls up.
 */
void fbcon_putc(struct fbcon *con, char c);

/* Call damage(ctx, x, y, w, h) for every rectangle of pixels the console changes from
 * now on, as a back buffer needs to know what to copy to the screen. */
void fbcon_set_damage(struct fbcon *con, void (*damage)(void *ctx, u32 x, u32 y, u32 w, u32 h),
		      void *ctx);

/* Empty every cell, paint the whole screen in the background color and put the cursor
 * at the top left. */
void fbcon_clear(struct fbcon *con);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_FBCON_H */
