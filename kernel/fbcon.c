/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Framebuffer text console. The characters are kept in a cell array, so scrolling
 * redraws from it instead of reading pixels back (screen memory is uncached and slow
 * to read on real hardware).
 */

#include "fbcon.h"

/* Tell whoever asked which pixels changed. */
static void changed(const struct fbcon *con, u32 x, u32 y, u32 w, u32 h)
{
	if (con->damage)
		con->damage(con->damage_ctx, x, y, w, h);
}

void fbcon_set_damage(struct fbcon *con, void (*damage)(void *ctx, u32 x, u32 y, u32 w, u32 h),
		      void *ctx)
{
	con->damage = damage;
	con->damage_ctx = ctx;
}

u32 fbcon_scale(u32 width, u32 height)
{
	for (u32 s = FBCON_SCALE_MAX; s > 1; s--)
		if (width / FBCON_CELL_W(s) >= FBCON_MIN_COLS &&
		    height / FBCON_CELL_H(s) >= FBCON_MIN_ROWS)
			return s;
	return 1;
}

u32 fbcon_cols(const struct fb *fb)
{
	return fb->width / FBCON_CELL_W(fbcon_scale(fb->width, fb->height));
}

u32 fbcon_rows(const struct fb *fb)
{
	return fb->height / FBCON_CELL_H(fbcon_scale(fb->width, fb->height));
}

usize fbcon_cells_needed(const struct fb *fb)
{
	return (usize)fbcon_cols(fb) * fbcon_rows(fb);
}

/* Draw cell (col, row) holding c. */
static void draw_cell(const struct fbcon *con, u32 col, u32 row, char c)
{
	const struct fb *fb = con->fb;
	uptr top = fb->base + (uptr)row * con->cell_h * fb->stride +
		   (uptr)col * con->cell_w * FB_BYTES_PER_PIXEL;

	for (u32 y = 0; y < con->cell_h; y++) {
		volatile u32 *p = (volatile u32 *)(top + (uptr)y * fb->stride);
		/* Font row, or none in the blank rows above and below the glyph. */
		u32 fy = y / con->scale;
		bool glyph_row = fy >= 1 && fy <= FONT_HEIGHT;

		for (u32 x = 0; x < con->cell_w; x++) {
			bool on = glyph_row && font_pixel(c, x / con->scale, fy - 1);

			p[x] = on ? FBCON_FG : FBCON_BG;
		}
	}
	changed(con, col * con->cell_w, row * con->cell_h, con->cell_w, con->cell_h);
}

static void redraw(const struct fbcon *con)
{
	for (u32 row = 0; row < con->rows; row++)
		for (u32 col = 0; col < con->cols; col++)
			draw_cell(con, col, row, con->cells[row * con->cols + col]);
}

bool fbcon_init(struct fbcon *con, const struct fb *fb, char *cells, usize ncells)
{
	usize need = fbcon_cells_needed(fb);

	if (need == 0 || ncells < need)
		return false;
	con->fb = fb;
	con->damage = NULL;
	con->damage_ctx = NULL;
	con->cells = cells;
	con->scale = fbcon_scale(fb->width, fb->height);
	con->cell_w = FBCON_CELL_W(con->scale);
	con->cell_h = FBCON_CELL_H(con->scale);
	con->cols = fbcon_cols(fb);
	con->rows = fbcon_rows(fb);
	fbcon_clear(con);
	return true;
}

void fbcon_clear(struct fbcon *con)
{
	usize n = (usize)con->cols * con->rows;

	for (usize i = 0; i < n; i++)
		con->cells[i] = ' ';
	con->cx = 0;
	con->cy = 0;
	/* Also the strips right of and below the last whole cells. */
	fb_fill_rect(con->fb, 0, 0, con->fb->width, con->fb->height, FBCON_BG);
	changed(con, 0, 0, con->fb->width, con->fb->height);
}

/* Move every line up by one and clear the last. */
static void scroll(struct fbcon *con)
{
	usize line = con->cols, n = (usize)con->cols * (con->rows - 1);

	for (usize i = 0; i < n; i++)
		con->cells[i] = con->cells[i + line];
	for (usize i = 0; i < line; i++)
		con->cells[n + i] = ' ';
	redraw(con);
}

static void newline(struct fbcon *con)
{
	con->cx = 0;
	if (++con->cy == con->rows) {
		scroll(con);
		con->cy = con->rows - 1;
	}
}

void fbcon_putc(struct fbcon *con, char c)
{
	switch (c) {
	case '\n':
		newline(con);
		return;
	case '\r':
		con->cx = 0;
		return;
	case '\b':
		if (con->cx > 0)
			con->cx--;
		return;
	case '\t':
		do
			fbcon_putc(con, ' ');
		while (con->cx % FBCON_TAB != 0 && con->cx < con->cols);
		return;
	default:
		break;
	}
	/* Wrap only when another character comes, so a full line leaves no blank one. */
	if (con->cx == con->cols)
		newline(con);
	con->cells[con->cy * con->cols + con->cx] = c;
	draw_cell(con, con->cx, con->cy, c);
	con->cx++;
}
