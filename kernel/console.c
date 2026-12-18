/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel console: connects kprintf to hal_console_putc and, once a screen is
 * attached, to a text console on it.
 */

#include "console.h"
#include "arch.h"
#include "backbuf.h"
#include "fbcon.h"
#include "hal.h"
#include "heap.h"
#include "lib/cursor.h"
#include "lib/kprintf.h"
#include "pointer.h"
#include "version.h"
#include "wm.h"

/* Output before a screen is attached, kept for it: a ring of the latest bytes. */
static char early[CONSOLE_EARLY_LOG];
static usize early_len; /* bytes ever written to the ring */

static struct fbcon screen;
static bool on_screen;
/* The console draws into this buffer in memory; only changed parts reach the screen. */
static struct backbuf back;
static bool use_back;

static void back_damage(void *ctx, u32 x, u32 y, u32 w, u32 h)
{
	backbuf_damage(ctx, x, y, w, h);
}

/* The desktop (console_desktop): a window manager drawing into the back buffer, and the
 * console in one of its windows. */
#define DESKTOP_COLOR	  0x5b7fa6u /* until wallpapers come */
#define DESKTOP_MARGIN	  20	    /* free space around the console's window */
#define DESKTOP_TOP	  40	    /* above it: room for the top bar */
#define DESKTOP_CONSOLE_W 800	    /* narrowest console window, if the screen allows */

static struct wm wm;
static struct gfx_surface desk;
static struct fb win_fb; /* the console window's content */
static u32 win_id;
static bool desktop_on;

/* The About window (console_about): its content is drawn once into about_pixels, kept
 * for the next time it opens (freeing memory from the mouse's interrupt is not safe). */
#define ABOUT_W	     420
#define ABOUT_H	     180
#define ABOUT_MARGIN 20 /* from the screen's right edge */
#define ABOUT_TOP    80
#define ABOUT_BG     0xffffffu
#define ABOUT_FG     0x1c1c24u
static u32 *about_pixels;
static u32 about_id;

/* The window manager changed r: draw it into the back buffer and note it for the screen. */
static void wm_damaged(void *ctx, struct gfx_rect r)
{
	(void)ctx;
	r = gfx_rect_intersect(r, gfx_surface_rect(&desk));
	if (gfx_rect_empty(r))
		return;
	wm_draw(&wm, r);
	backbuf_damage(&back, (u32)r.x, (u32)r.y, (u32)r.w, (u32)r.h);
}

/* The console changed part of its window's content. */
static void win_damage(void *ctx, u32 x, u32 y, u32 w, u32 h)
{
	(void)ctx;
	wm_content_changed(&wm, win_id, (struct gfx_rect){(s32)x, (s32)y, (s32)w, (s32)h});
}

/* Bring the screen up to date with the back buffer. */
static void show(void)
{
	if (use_back)
		(void)backbuf_present(&back);
}

/*
 * The mouse moved: the arrow follows it, and on the desktop the windows answer it
 * (focus, drag). The arrow first appears with the first movement or button report, so
 * a machine without a mouse shows none. The console's own window cannot be closed: it
 * is the only way to type commands.
 */
static void pointer_moved(u32 x, u32 y, u32 buttons)
{
	unsigned long flags = arch_irq_save();

	if (desktop_on) {
		u32 clicked = wm_pointer(&wm, (s32)x, (s32)y, buttons);

		if (clicked && clicked == about_id) {
			wm_close(&wm, about_id);
			about_id = 0;
		}
	}
	backbuf_move_overlay(&back, (s32)x, (s32)y);
	show();
	arch_irq_restore(flags);
}

/* Serial terminals need CR+LF to start a new line; kernel code just writes '\n'. */
static void console_sink(char c, void *ctx)
{
	(void)ctx;
	if (c == '\n')
		hal_console_putc('\r');
	hal_console_putc(c);

	/* Any thread or interrupt handler may print: one character at a time. */
	unsigned long flags = arch_irq_save();

	if (on_screen) {
		fbcon_putc(&screen, c);
		show();
	} else
		early[early_len++ % CONSOLE_EARLY_LOG] = c;
	arch_irq_restore(flags);
}

bool console_attach_screen(const struct fb *fb)
{
	usize ncells = fbcon_cells_needed(fb);
	char *cells = ncells ? kmalloc(ncells) : NULL;
	/* The back buffer; without memory for it, the console draws on the screen directly. */
	u32 *pixels = kmalloc((usize)fb->width * fb->height * FB_BYTES_PER_PIXEL);

	use_back = pixels && backbuf_init(&back, fb, pixels);
	if (!use_back) {
		kfree(pixels);
		pixels = NULL;
	}
	if (!cells || !fbcon_init(&screen, use_back ? &back.back : fb, cells, ncells)) {
		kfree(cells);
		kfree(pixels);
		use_back = false;
		return false;
	}
	if (use_back) {
		fbcon_set_damage(&screen, back_damage, &back);
		backbuf_damage(&back, 0, 0, fb->width, fb->height);
		/* The pointer's arrow floats above the text (only with the back buffer). */
		(void)backbuf_set_overlay(&back, cursor_arrow(), CURSOR_KEY);
	}

	unsigned long flags = arch_irq_save();
	usize start = early_len > CONSOLE_EARLY_LOG ? early_len - CONSOLE_EARLY_LOG : 0;

	for (usize i = start; i < early_len; i++)
		fbcon_putc(&screen, early[i % CONSOLE_EARLY_LOG]);
	show();
	on_screen = true;
	arch_irq_restore(flags);
	if (use_back)
		pointer_set_listener(pointer_moved);
	return true;
}

void console_write(const char *buf, usize len)
{
	for (usize i = 0; i < len; i++)
		console_sink(buf[i], NULL);
}

void console_write_untrusted(const char *buf, usize len)
{
	for (usize i = 0; i < len; i++) {
		u8 c = (u8)buf[i];

		console_sink((c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7f)) ? (char)c : '?',
			     NULL);
	}
}

/* ECMA-48 control sequences: erase the whole display, then cursor to row 1, column 1. */
#define CONSOLE_SERIAL_CLEAR "\x1b[2J\x1b[H"

void console_clear(void)
{
	for (const char *s = CONSOLE_SERIAL_CLEAR; *s; s++)
		hal_console_putc(*s);

	unsigned long flags = arch_irq_save();

	if (on_screen) {
		fbcon_clear(&screen);
		show();
	}
	arch_irq_restore(flags);
}

/* Write the text of old's rows that fit into con, the last ones first kept (trailing
 * spaces dropped, each row cut to con's width so none wraps). */
static void copy_text(struct fbcon *con, const struct fbcon *old)
{
	u32 used = old->cy + 1, first = used > con->rows ? used - con->rows : 0;

	for (u32 r = first; r < used; r++) {
		const char *row = old->cells + (usize)r * old->cols;
		u32 len = r == old->cy ? old->cx : old->cols;

		while (len > 0 && row[len - 1] == ' ')
			len--;
		if (len > con->cols)
			len = con->cols;
		if (r > first)
			fbcon_putc(con, '\n');
		for (u32 i = 0; i < len; i++)
			fbcon_putc(con, row[i]);
	}
}

bool console_desktop(void)
{
	if (desktop_on)
		return true;
	if (!on_screen || !use_back)
		return false;

	/* The console's window: the screen's height, and 5/8 of its width but at least
	 * DESKTOP_CONSOLE_W (64 characters at the usual text size), so other windows have
	 * room beside it. */
	const struct fb *scr = back.screen;
	s32 full = (s32)scr->width - 2 * DESKTOP_MARGIN, w = (s32)(scr->width * 5 / 8);

	if (w < DESKTOP_CONSOLE_W)
		w = DESKTOP_CONSOLE_W;
	if (w > full)
		w = full;
	struct gfx_rect frame = {DESKTOP_MARGIN, DESKTOP_TOP, w,
				 (s32)scr->height - DESKTOP_TOP - DESKTOP_MARGIN};

	if (frame.w < WM_MIN_W || frame.h < WM_MIN_H)
		return false;

	struct gfx_rect c = wm_content_rect(frame);
	struct fb wfb = {
	    .width = (u32)c.w, .height = (u32)c.h, .stride = (u32)c.w * FB_BYTES_PER_PIXEL};
	u32 *pixels = kmalloc((usize)c.w * c.h * FB_BYTES_PER_PIXEL);
	usize ncells;
	char *cells;

	wfb.base = (uptr)pixels;
	ncells = fbcon_cells_needed(&wfb);
	cells = ncells ? kmalloc(ncells) : NULL;
	if (!pixels || !cells) {
		kfree(pixels);
		kfree(cells);
		return false;
	}

	unsigned long flags = arch_irq_save();
	struct fbcon old = screen;

	win_fb = wfb;
	desk = (struct gfx_surface){(u32 *)back.back.base, back.back.width, back.back.height,
				    back.back.stride / FB_BYTES_PER_PIXEL};
	wm_init(&wm, &desk, DESKTOP_COLOR);
	if (!fbcon_init(&screen, &win_fb, cells, ncells) ||
	    !(win_id = wm_open(&wm, frame, "Console", pixels))) {
		screen = old;
		arch_irq_restore(flags);
		kfree(pixels);
		kfree(cells);
		return false;
	}
	copy_text(&screen, &old);
	fbcon_set_damage(&screen, win_damage, NULL);
	wm.damage = wm_damaged;
	wm_damaged(NULL, gfx_surface_rect(&desk)); /* the whole desktop, once */
	desktop_on = true;
	show();
	arch_irq_restore(flags);
	kfree(old.cells);
	kprintf("Desktop: the console is in a window, %ux%u characters\n", screen.cols,
		screen.rows);
	return true;
}

bool console_has_focus(void)
{
	unsigned long flags = arch_irq_save();
	bool focus = !desktop_on || wm_focused(&wm) == win_id;

	arch_irq_restore(flags);
	return focus;
}

bool console_about(void)
{
	if (!desktop_on)
		return false;
	struct gfx_rect c = wm_content_rect((struct gfx_rect){0, 0, ABOUT_W, ABOUT_H});

	if (!about_pixels) {
		u32 *p = kmalloc((usize)c.w * c.h * FB_BYTES_PER_PIXEL);

		if (!p)
			return false;
		struct gfx_surface s = {p, (u32)c.w, (u32)c.h, (u32)c.w};
		struct gfx_rect all = {0, 0, c.w, c.h};
		static const char line1[] = WYRM_NAME " " WYRM_VERSION;
		static const char line2[] = "Drag a window by its title bar.";

		gfx_fill_rect(&s, all, all, ABOUT_BG);
		gfx_text(&s, all, 16, 16, line1, sizeof(line1) - 1, 2, ABOUT_FG);
		gfx_text(&s, all, 16, 48, line2, sizeof(line2) - 1, 2, ABOUT_FG);
		about_pixels = p;
	}

	unsigned long flags = arch_irq_save();
	struct gfx_rect frame = {(s32)desk.width - ABOUT_MARGIN - ABOUT_W, ABOUT_TOP, ABOUT_W,
				 ABOUT_H};

	if (about_id)
		wm_raise(&wm, about_id);
	else
		about_id = wm_open(&wm, frame, "About", about_pixels);
	show();
	arch_irq_restore(flags);
	return about_id != 0;
}

void console_init(void)
{
	kprintf_set_output(console_sink, NULL);
}
