/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the screen back buffer (kernel/backbuf.c) and the text console drawing
 * through it, run by tests/backbuf_test.sh. The "screen" is memory with guard pixels
 * around it and past the end of each row, so a copy outside the screen is caught.
 * Also the overlay floating above the picture (the mouse pointer) and its arrow
 * (lib/cursor.c).
 */

#include "backbuf.h"
#include "fbcon.h"
#include "lib/cursor.h"

int puts(const char *s);
int printf(const char *fmt, ...);
void *calloc(unsigned long n, unsigned long size);
void free(void *p);

#define GUARD  0xdeadbeefu
#define UNSEEN 0x11111111u /* screen pixels nothing has been copied to */
#define W      40u
#define H      30u
#define PAD    4u /* guard rows above and below; extra pixels at the end of each row */

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

static u32 screen_mem[(H + 2 * PAD) * (W + PAD)];
static u32 back_mem[W * H];
static struct fb screen;

static void reset_screen(void)
{
	for (usize i = 0; i < sizeof(screen_mem) / sizeof(screen_mem[0]); i++)
		screen_mem[i] = GUARD;
	screen.base = (uptr)(screen_mem + PAD * (W + PAD));
	screen.width = W;
	screen.height = H;
	screen.stride = (W + PAD) * FB_BYTES_PER_PIXEL;
	for (u32 y = 0; y < H; y++)
		for (u32 x = 0; x < W; x++)
			((u32 *)screen.base)[y * (W + PAD) + x] = UNSEEN;
}

static u32 on_screen(u32 x, u32 y)
{
	return ((const u32 *)screen.base)[y * (W + PAD) + x];
}

static bool guards_intact(void)
{
	for (u32 y = 0; y < H + 2 * PAD; y++)
		for (u32 x = 0; x < W + PAD; x++) {
			bool in = y >= PAD && y < PAD + H && x < W;

			if (!in && screen_mem[y * (W + PAD) + x] != GUARD)
				return false;
		}
	return true;
}

/* Fill the whole back buffer with a different value per pixel. */
static void paint_back(void)
{
	for (u32 i = 0; i < W * H; i++)
		back_mem[i] = 0x100000u + i;
}

static bool in(u32 x, u32 y, u32 rx, u32 ry, u32 rw, u32 rh)
{
	return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

static void test_present(void)
{
	struct backbuf b;
	struct fb bad = {0, 0, 10, 0};

	reset_screen();
	check(!backbuf_init(&b, &screen, NULL), "init: accepted no memory");
	check(!backbuf_init(&b, &bad, back_mem), "init: accepted an empty screen");
	bad.width = 10;
	bad.height = 10;
	bad.stride = 9 * FB_BYTES_PER_PIXEL;
	check(!backbuf_init(&b, &bad, back_mem), "init: accepted rows shorter than the width");
	check(backbuf_init(&b, &screen, back_mem), "init: refused a good screen");
	check(backbuf_present(&b) == 0 && on_screen(0, 0) == UNSEEN,
	      "present: copied before anything changed");

	/* Only the changed rectangle reaches the screen, exactly. */
	paint_back();
	backbuf_damage(&b, 5, 7, 10, 4);
	check(backbuf_present(&b) == 40, "present: wrong pixel count");
	bool ok = true;

	for (u32 y = 0; y < H; y++)
		for (u32 x = 0; x < W; x++)
			ok = ok && on_screen(x, y) ==
				       (in(x, y, 5, 7, 10, 4) ? back_mem[y * W + x] : UNSEEN);
	check(ok, "present: wrong pixels on the screen");
	check(backbuf_present(&b) == 0, "present: the list was not emptied");

	/* Damage past the edges is cut to the screen; empty or outside damage is ignored. */
	backbuf_damage(&b, W - 3, H - 2, 0xffffffffu, 0xffffffffu);
	backbuf_damage(&b, W, 0, 5, 5);
	backbuf_damage(&b, 0, H, 5, 5);
	backbuf_damage(&b, 3, 3, 0, 5);
	check(backbuf_present(&b) == 6 && on_screen(W - 1, H - 1) == back_mem[W * H - 1],
	      "damage: not cut to the screen");
	check(guards_intact(), "present: wrote outside the screen");

	/* A rectangle inside one already noted adds nothing. */
	backbuf_damage(&b, 0, 0, 20, 20);
	backbuf_damage(&b, 2, 2, 5, 5);
	check(b.ndirty == 1 && backbuf_present(&b) == 400, "damage: a contained rectangle counted");
}

static void test_overflow(void)
{
	struct backbuf b;

	reset_screen();
	backbuf_init(&b, &screen, back_mem);
	paint_back();
	/* More single pixels than the list holds: merged into one rectangle covering all. */
	for (u32 i = 0; i <= BACKBUF_DIRTY_MAX; i++)
		backbuf_damage(&b, 2 + i, 3 + (i % 5), 1, 1);
	check(b.ndirty <= BACKBUF_DIRTY_MAX, "overflow: the list grew past its size");
	backbuf_present(&b);
	bool ok = true;

	for (u32 i = 0; i <= BACKBUF_DIRTY_MAX; i++) {
		u32 x = 2 + i, y = 3 + (i % 5);

		ok = ok && on_screen(x, y) == back_mem[y * W + x];
	}
	check(ok, "overflow: a changed pixel was lost");
	check(guards_intact(), "overflow: wrote outside the screen");
}

static void back_damage(void *ctx, u32 x, u32 y, u32 w, u32 h)
{
	backbuf_damage(ctx, x, y, w, h);
}

/* The console drawing through the back buffer: the screen ends up exactly like the
 * buffer, and a character copies just its cell. */
static void test_console(void)
{
	struct backbuf b;
	struct fbcon con;
	static char cells[(W / FBCON_CELL_W(1)) * (H / FBCON_CELL_H(1))]; /* scale 1 */

	reset_screen();
	check(backbuf_init(&b, &screen, back_mem), "console: no back buffer");
	check(fbcon_init(&con, &b.back, cells, sizeof(cells)), "console: did not start");
	fbcon_set_damage(&con, back_damage, &b);
	backbuf_damage(&b, 0, 0, W, H);
	fbcon_putc(&con, 'A');
	backbuf_present(&b);
	bool same = true;

	for (u32 y = 0; y < H; y++)
		for (u32 x = 0; x < W; x++)
			same = same && on_screen(x, y) == back_mem[y * W + x];
	check(same, "console: the screen differs from the back buffer");
	fbcon_putc(&con, 'B');
	check(backbuf_present(&b) == (u64)con.cell_w * con.cell_h,
	      "console: a character copied more than its cell");
	fbcon_clear(&con);
	check(backbuf_present(&b) == (u64)W * H, "console: clear did not copy the screen");
	check(guards_intact(), "console: wrote outside the screen");
}

/* The overlay used below: 5x4, its key pixels in a pattern, a stride past its width. */
#define OW  5
#define OH  4
#define KEY 0xabcdefu

static u32 over_mem[OH * (OW + 2)];
static const struct gfx_surface over_img = {over_mem, OW, OH, OW + 2};

static void make_overlay(void)
{
	for (u32 y = 0; y < OH; y++)
		for (u32 x = 0; x < OW + 2; x++)
			over_mem[y * (OW + 2) + x] = x >= OW		? GUARD
						     : (x + y) % 3 == 0 ? KEY
									: 0x200000u + y * OW + x;
}

/* The whole screen is the back buffer with the overlay at ox, oy on top (if shown). */
static bool screen_is_model(bool shown, s64 ox, s64 oy)
{
	for (u32 y = 0; y < H; y++)
		for (u32 x = 0; x < W; x++) {
			u32 want = back_mem[y * W + x];

			if (shown && x >= ox && y >= oy && x < ox + OW && y < oy + OH) {
				u32 p = over_mem[(y - oy) * (OW + 2) + (x - ox)];

				if (p != KEY)
					want = p;
			}
			if (on_screen(x, y) != want)
				return false;
		}
	return true;
}

static void test_overlay(void)
{
	struct backbuf b;
	struct gfx_surface huge = {over_mem, GFX_COORD_MAX + 1u, 1, GFX_COORD_MAX + 1u};
	struct gfx_surface short_rows = {over_mem, OW, OH, OW - 1};

	reset_screen();
	make_overlay();
	backbuf_init(&b, &screen, back_mem);
	paint_back();
	backbuf_move_overlay(&b, 3, 3); /* no overlay yet: nothing happens */
	check(!backbuf_set_overlay(&b, &huge, KEY), "overlay: accepted a too-wide picture");
	check(!backbuf_set_overlay(&b, &short_rows, KEY), "overlay: accepted a short stride");
	check(backbuf_set_overlay(&b, &over_img, KEY), "overlay: refused a good picture");
	backbuf_damage(&b, 0, 0, W, H);
	backbuf_present(&b);
	check(screen_is_model(false, 0, 0), "overlay: shown before it was moved");

	/* Shown: only its rectangle is copied, key pixels showing the picture under it. */
	backbuf_move_overlay(&b, 10, 10);
	check(backbuf_present(&b) == OW * OH, "overlay: showing copied more than it covers");
	check(screen_is_model(true, 10, 10), "overlay: wrong pixels where it is shown");

	/* Moved (overlapping its old place, then far away): what was under it comes back. */
	backbuf_move_overlay(&b, 12, 11);
	backbuf_present(&b);
	check(screen_is_model(true, 12, 11), "overlay: the old place was not restored");
	backbuf_move_overlay(&b, 30, 2);
	backbuf_present(&b);
	check(screen_is_model(true, 30, 2), "overlay: a far move left a trail");

	/* The same place again changes nothing. */
	backbuf_move_overlay(&b, 30, 2);
	check(backbuf_present(&b) == 0, "overlay: a move to the same place copied pixels");

	/* Drawing under it: the overlay stays on top, the new picture shows around it. */
	for (u32 y = 0; y < H; y++)
		for (u32 x = 0; x < W; x++)
			back_mem[y * W + x] ^= 0x5a5a5au;
	backbuf_damage(&b, 0, 0, W, H);
	backbuf_present(&b);
	check(screen_is_model(true, 30, 2), "overlay: lost when the picture under it changed");

	/* Partly or wholly past every edge, and at extreme coordinates. */
	static const s32 places[][2] = {
	    {-2, -1},
	    {W - 2, H - 1},
	    {-OW, 5},
	    {W, H},
	    {-100, -100},
	    {W - 1, -3},
	    {-4, H - 2},
	    {0x7fffffff, 0},
	    {0, (s32)0x80000000},
	    {(s32)0x80000000, 0x7fffffff},
	    {0, 0},
	    {W - OW, H - OH},
	};

	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		s32 x = places[i][0], y = places[i][1];

		backbuf_move_overlay(&b, x, y);
		backbuf_present(&b);
		if (!screen_is_model(true, x, y)) {
			printf("overlay: wrong screen at %d,%d\n", x, y);
			failures++;
		}
	}
	check(guards_intact(), "overlay: wrote outside the screen");

	/* Taken away: the screen is the picture alone again. */
	backbuf_move_overlay(&b, 7, 8);
	backbuf_present(&b);
	check(backbuf_set_overlay(&b, NULL, 0), "overlay: could not be taken away");
	backbuf_present(&b);
	check(screen_is_model(false, 0, 0), "overlay: left behind when taken away");
	backbuf_move_overlay(&b, 1, 1);
	check(backbuf_present(&b) == 0, "overlay: moved after it was taken away");
}

/* The arrow: its size, its tip at the top-left pixel, three colors only, and an outline
 * that closes the fill in (no fill pixel touches a see-through one or the edge). */
static void test_arrow(void)
{
	const struct gfx_surface *a = cursor_arrow();
	bool colors = true, closed = true;

	check(a == cursor_arrow(), "arrow: a different surface on the second call");
	check(a->width == CURSOR_W && a->height == CURSOR_H && a->stride >= a->width,
	      "arrow: wrong size");
	check(a->pixels[0] == CURSOR_OUTLINE, "arrow: the tip is not at the top left");
	check(CURSOR_KEY != CURSOR_OUTLINE && CURSOR_KEY != CURSOR_FILL,
	      "arrow: the key is one of its colors");
	for (u32 y = 0; y < a->height; y++)
		for (u32 x = 0; x < a->width; x++) {
			u32 p = a->pixels[y * a->stride + x];

			colors =
			    colors && (p == CURSOR_OUTLINE || p == CURSOR_FILL || p == CURSOR_KEY);
			if (p != CURSOR_FILL)
				continue;
			static const s32 d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

			for (int k = 0; k < 4; k++) {
				s64 nx = (s64)x + d[k][0], ny = (s64)y + d[k][1];

				closed = closed && nx >= 0 && ny >= 0 && nx < a->width &&
					 ny < a->height &&
					 a->pixels[ny * a->stride + nx] != CURSOR_KEY;
			}
		}
	check(colors, "arrow: a pixel of another color");
	check(closed, "arrow: the outline has a gap");
}

int main(void)
{
	test_present();
	test_overflow();
	test_console();
	test_overlay();
	test_arrow();
	if (failures) {
		printf("backbuf_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("backbuf_test: all passed");
	return 0;
}
