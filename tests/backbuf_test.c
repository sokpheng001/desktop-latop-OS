/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the screen back buffer (kernel/backbuf.c) and the text console drawing
 * through it, run by tests/backbuf_test.sh. The "screen" is memory with guard pixels
 * around it and past the end of each row, so a copy outside the screen is caught.
 */

#include "backbuf.h"
#include "fbcon.h"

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
	static char cells[(W / FBCON_CELL_W) * (H / FBCON_CELL_H)];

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
	check(backbuf_present(&b) == FBCON_CELL_W * FBCON_CELL_H,
	      "console: a character copied more than its cell");
	fbcon_clear(&con);
	check(backbuf_present(&b) == (u64)W * H, "console: clear did not copy the screen");
	check(guards_intact(), "console: wrote outside the screen");
}

int main(void)
{
	test_present();
	test_overflow();
	test_console();
	if (failures) {
		printf("backbuf_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("backbuf_test: all passed");
	return 0;
}
