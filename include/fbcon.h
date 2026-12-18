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

/*
 * Each font pixel is drawn as a scale x scale square. A cell is the glyph plus one blank
 * column on the right and one blank row above and below it. The scale follows the
 * screen: the largest (up to FBCON_SCALE_MAX) that still gives at least FBCON_MIN_COLS x
 * FBCON_MIN_ROWS cells, so text stays readable on high-resolution screens and a small
 * screen still holds a useful amount of it; 1 if even that falls short.
 */
#define FBCON_CELL_W(scale) ((FONT_WIDTH + 1u) * (scale))
#define FBCON_CELL_H(scale) ((FONT_HEIGHT + 2u) * (scale))
#define FBCON_SCALE_MAX	    8u
#define FBCON_MIN_COLS	    64u
#define FBCON_MIN_ROWS	    30u

/* Colors: light gray text on a very dark blue background. */
#define FBCON_FG 0xd0d0d0u
#define FBCON_BG 0x000030u

/* Tab stops every FBCON_TAB columns. */
#define FBCON_TAB 8u

struct fbcon {
	const struct fb *fb;
	char *cells; /* cols * rows characters, row by row */
	u32 cols, rows;
	u32 scale;	    /* font pixel size, from fbcon_scale */
	u32 cell_w, cell_h; /* a cell in pixels */
	u32 cx, cy;	    /* cursor: where the next character goes */
	/* Told of every pixel rectangle the console changes (NULL: nobody to tell). */
	void (*damage)(void *ctx, u32 x, u32 y, u32 w, u32 h);
	void *damage_ctx;
};

/* The font scale a console on a width x height screen uses (see above). */
u32 fbcon_scale(u32 width, u32 height);

/* Columns and rows of text a console on fb has. */
u32 fbcon_cols(const struct fb *fb);
u32 fbcon_rows(const struct fb *fb);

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
