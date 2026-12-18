/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * The mouse pointer's arrow, drawn for this project as text, one string per pixel row:
 * '#' the outline, 'o' the fill, '.' not part of the arrow.
 */

#include "lib/cursor.h"

static const char arrow[CURSOR_H][CURSOR_W + 1] = {
    "#...........", "##..........", "#o#.........", "#oo#........", "#ooo#.......",
    "#oooo#......", "#ooooo#.....", "#oooooo#....", "#ooooooo#...", "#oooooooo#..",
    "#ooooooooo#.", "#oooooo#####", "#ooo#oo#....", "#oo##oo#....", "#o#..#oo#...",
    "##...#oo#...", "......#oo#..", "......#oo#..", ".......##...",
};

static u32 pixels[CURSOR_H * CURSOR_W];
static struct gfx_surface surface;

const struct gfx_surface *cursor_arrow(void)
{
	if (!surface.pixels) {
		for (u32 y = 0; y < CURSOR_H; y++)
			for (u32 x = 0; x < CURSOR_W; x++) {
				char c = arrow[y][x];

				pixels[y * CURSOR_W + x] = c == '#'   ? CURSOR_OUTLINE
							   : c == 'o' ? CURSOR_FILL
								      : CURSOR_KEY;
			}
		surface = (struct gfx_surface){pixels, CURSOR_W, CURSOR_H, CURSOR_W};
	}
	return &surface;
}
