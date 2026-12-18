/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the window manager (kernel/wm.c), run by tests/wm_test.sh. The surface
 * has guard pixels around it; after every change the whole surface is compared with a
 * model: the desktop where no window is, exactly the topmost window's content inside its
 * content area, and only window chrome (never the desktop or any content) elsewhere.
 */

#include "pointer.h"
#include "wm.h"

int puts(const char *s);
int printf(const char *fmt, ...);

#define GUARD 0xdeadbeefu
#define DESK  0x123456u
#define SW    260
#define SH    180
#define PAD   8

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

static u32 buf[(SH + 2 * PAD) * (SW + 2 * PAD)];
static struct gfx_surface surf = {buf + PAD * (SW + 2 * PAD) + PAD, SW, SH, SW + 2 * PAD};

static void reset_surface(void)
{
	for (usize i = 0; i < sizeof(buf) / sizeof(buf[0]); i++)
		buf[i] = GUARD;
}

static bool guards_intact(void)
{
	for (s32 y = 0; y < SH + 2 * PAD; y++)
		for (s32 x = 0; x < SW + 2 * PAD; x++) {
			bool in = y >= PAD && y < PAD + SH && x >= PAD && x < PAD + SW;

			if (!in && buf[y * (SW + 2 * PAD) + x] != GUARD)
				return false;
		}
	return true;
}

/* Content of window k: a different value per pixel, in its own range. */
#define CONTENT(k) (0x1000000u + (u32)(k) * 0x100000u) /* above every 24-bit colour */
static u32 content[3][200 * 160];

static void fill_content(int k, struct gfx_rect frame)
{
	struct gfx_rect c = wm_content_rect(frame);

	for (s32 i = 0; i < c.w * c.h; i++)
		content[k][i] = CONTENT(k) + (u32)i;
}

static bool is_content(u32 p)
{
	return p >= CONTENT(0) && p < CONTENT(3);
}

/* The whole surface against the model. */
static bool matches_model(struct wm *wm)
{
	for (s32 y = 0; y < SH; y++)
		for (s32 x = 0; x < SW; x++) {
			u32 p = surf.pixels[y * (s32)surf.stride + x];
			u32 id = wm_window_at(wm, x, y);

			if (!id) {
				if (p != DESK)
					return printf("model: %d,%d should be desktop\n", x, y),
					       false;
				continue;
			}
			const struct wm_window *w = wm_find(wm, id);
			struct gfx_rect c = wm_content_rect(w->frame);
			struct gfx_rect inner = {w->frame.x + 1, w->frame.y + 1, w->frame.w - 2,
						 w->frame.h - 2};
			bool in_content = x >= c.x && y >= c.y && x < c.x + c.w && y < c.y + c.h &&
					  wm_frame_holds(inner, WM_RADIUS - WM_BORDER, x, y);

			if (in_content) {
				u32 want =
				    w->content
					.pixels[(y - c.y) * (s32)w->content.stride + (x - c.x)];

				if (p != want)
					return printf("model: %d,%d not the content\n", x, y),
					       false;
			} else if (p == DESK || is_content(p)) {
				return printf("model: %d,%d not chrome (%06x)\n", x, y, p), false;
			}
		}
	return guards_intact();
}

static void test_holds(void)
{
	struct gfx_rect f = {10, 20, 60, 50};
	bool mirror = true;

	check(!wm_frame_holds(f, 22, 10, 20) && !wm_frame_holds(f, 22, 69, 69),
	      "holds: a corner pixel inside");
	check(wm_frame_holds(f, 22, 40, 45) && wm_frame_holds(f, 22, 10, 45) &&
		  wm_frame_holds(f, 22, 40, 20),
	      "holds: the middle or an edge's middle outside");
	check(!wm_frame_holds(f, 22, 9, 45) && !wm_frame_holds(f, 22, 70, 45) &&
		  !wm_frame_holds(f, 22, 40, 70),
	      "holds: a pixel past the frame inside");
	for (s32 y = 0; y < 50; y++)
		for (s32 x = 0; x < 60; x++) {
			bool a = wm_frame_holds(f, 22, 10 + x, 20 + y);

			mirror = mirror && a == wm_frame_holds(f, 22, 69 - x, 20 + y) &&
				 a == wm_frame_holds(f, 22, 10 + x, 69 - y);
		}
	check(mirror, "holds: the corners are not mirror images");
	struct gfx_rect small = {0, 0, 6, 4};

	check(wm_frame_holds(small, 22, 3, 2) && !wm_frame_holds(small, 22, 0, 0),
	      "holds: the radius not limited by a small frame");
	check(wm_frame_holds(f, 0, 10, 20), "holds: radius 0 rounded a corner");
	struct gfx_rect empty = {0, 0, 0, 5},
			far = {0x7ffffff0, 0, 0x7fffffff, 100} /* reaches past the s32 range */;

	check(!wm_frame_holds(empty, 3, 0, 0), "holds: an empty frame holds a pixel");
	check(wm_frame_holds(far, 22, 0x7ffffff0 + 10, 50) &&
		  !wm_frame_holds(far, 22, 0x7ffffff0, 0),
	      "holds: wrong near the coordinate limit");
}

static struct gfx_rect damage_all;
static int damage_calls;

/* Each change is drawn at once, inside the call, as the kernel's console does: a
 * change reported before the window manager's state is updated shows up as a wrong
 * picture. The union of the rectangles is kept for the checks. */
static void on_damage(void *ctx, struct gfx_rect r)
{
	wm_draw(ctx, r);
	damage_calls++;
	if (gfx_rect_empty(damage_all)) {
		damage_all = r;
		return;
	}
	s64 x0 = r.x < damage_all.x ? r.x : damage_all.x,
	    y0 = r.y < damage_all.y ? r.y : damage_all.y;
	s64 x1 = (s64)r.x + r.w > (s64)damage_all.x + damage_all.w
		     ? (s64)r.x + r.w
		     : (s64)damage_all.x + damage_all.w;
	s64 y1 = (s64)r.y + r.h > (s64)damage_all.y + damage_all.h
		     ? (s64)r.y + r.h
		     : (s64)damage_all.y + damage_all.h;

	damage_all = (struct gfx_rect){(s32)x0, (s32)y0, (s32)(x1 - x0), (s32)(y1 - y0)};
}

static void forget_damage(void)
{
	damage_all = (struct gfx_rect){0, 0, 0, 0};
	damage_calls = 0;
}

static bool covers(struct gfx_rect outer, struct gfx_rect r)
{
	return r.x >= outer.x && r.y >= outer.y && r.x + r.w <= outer.x + outer.w &&
	       r.y + r.h <= outer.y + outer.h;
}

/* The changes were drawn as they were reported; start counting afresh. */
static void redraw_damage(struct wm *wm)
{
	(void)wm;
	forget_damage();
}

static void test_windows(void)
{
	struct wm wm;
	struct gfx_rect fa = {20, 15, 150, 110}, fb = {58, 60, 200, 105};
	struct gfx_rect whole = {0, 0, SW, SH};

	reset_surface();
	wm_init(&wm, &surf, DESK);
	wm.damage = on_damage;
	wm.damage_ctx = &wm;
	wm_draw(&wm, whole);
	check(matches_model(&wm), "windows: the empty desktop is wrong");

	/* Refused frames. */
	struct gfx_rect tiny = {0, 0, WM_MIN_W - 1, 100}, low = {0, 0, 200, WM_MIN_H - 1};
	struct gfx_rect huge = {0, 0, GFX_COORD_MAX + 1, 100}, out = {0x7fffff00, 0, 200, 100};

	check(!wm_open(&wm, tiny, "x", content[0]) && !wm_open(&wm, low, "x", content[0]) &&
		  !wm_open(&wm, huge, "x", content[0]) && !wm_open(&wm, out, "x", content[0]) &&
		  !wm_open(&wm, fa, "x", NULL),
	      "open: a bad window accepted");
	check(damage_calls == 0, "open: a refused window caused drawing");

	fill_content(0, fa);
	fill_content(1, fb);
	u32 a = wm_open(&wm, fa, "Files", content[0]);
	u32 b = wm_open(&wm, fb, "Terminal\x1b[2J", content[1]);

	check(a && b && a != b, "open: no ids");
	check(covers(damage_all, fa) && covers(damage_all, fb), "open: frames not redrawn");
	check(!__builtin_strcmp(wm_find(&wm, b)->title, "Terminal?[2J"),
	      "open: a control character kept in the title");
	redraw_damage(&wm);
	check(matches_model(&wm), "windows: two windows drawn wrong");
	/* The top window's chrome: its title text in the bar, the three buttons. */
	int ink = 0;

	for (s32 y = fb.y; y < fb.y + WM_TITLE_H; y++)
		for (s32 x = fb.x; x < fb.x + fb.w; x++)
			ink += surf.pixels[y * (s32)surf.stride + x] == WM_TITLE_FG;
	s32 by = fb.y + WM_TITLE_H / 2;

	check(ink > 20, "windows: no title text");
	check(surf.pixels[by * (s32)surf.stride + fb.x + 18] == WM_CLOSE &&
		  surf.pixels[by * (s32)surf.stride + fb.x + 38] == WM_MINIMISE &&
		  surf.pixels[by * (s32)surf.stride + fb.x + 58] == WM_MAXIMISE,
	      "windows: the buttons missing");
	check(wm_window_at(&wm, 100, 70) == b && wm_window_at(&wm, 30, 50) == a,
	      "windows: the wrong window at a point");
	/* The corner pixel of b, outside its rounding, shows a below it. */
	check(wm_window_at(&wm, 58, 60) == a, "windows: a rounded corner hides the window below");

	/* Raise a: it now covers b. */
	check(wm_raise(&wm, a) && covers(damage_all, fa), "raise: not redrawn");
	redraw_damage(&wm);
	check(matches_model(&wm) && wm_window_at(&wm, 100, 70) == a, "raise: a not on top");
	check(wm_raise(&wm, a) && damage_calls == 0, "raise: the top window redrawn again");

	/* Content changes: only that part, cut to the content area. */
	struct gfx_rect ca = wm_content_rect(fa);

	content[0][5 * ca.w + 7] = CONTENT(2) + 1;
	struct gfx_rect ch = {7, 5, 1000, 1}, want = {ca.x + 7, ca.y + 5, ca.w - 7, 1};

	wm_content_changed(&wm, a, ch);
	check(damage_calls == 1 && damage_all.x == want.x && damage_all.y == want.y &&
		  damage_all.w == want.w && damage_all.h == 1,
	      "content: the change not cut to the content area");
	redraw_damage(&wm);
	check(matches_model(&wm), "content: the change not shown");

	/* Move a partly off every edge: old and new places redrawn. */
	static const s32 moves[][2] = {{-40, -10}, {200, 120}, {-149, 50}, {30, 179}, {60, 30}};

	for (unsigned i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
		struct gfx_rect old = wm_find(&wm, a)->frame;

		check(wm_move(&wm, a, moves[i][0], moves[i][1]), "move: refused");
		check(covers(damage_all, old) && covers(damage_all, wm_find(&wm, a)->frame),
		      "move: old or new place not redrawn");
		redraw_damage(&wm);
		if (!matches_model(&wm)) {
			printf("move: wrong after moving to %d,%d\n", moves[i][0], moves[i][1]);
			failures++;
		}
	}

	/* Close b: the desktop and a come back. */
	check(wm_close(&wm, b) && !wm_find(&wm, b), "close: still open");
	redraw_damage(&wm);
	check(matches_model(&wm), "close: wrong afterwards");
	check(!wm_close(&wm, b) && !wm_raise(&wm, b) && !wm_move(&wm, b, 0, 0) && !wm_close(&wm, 0),
	      "close: a closed window still answers");

	/* A long title is cut; a narrow window draws no title text past its margins. */
	static const char long_title[] = "A title much longer than any window could ever show";

	struct gfx_rect fc = {5, 5, WM_MIN_W, 60};

	fill_content(2, fc); /* before it opens: it is drawn at once */
	u32 c = wm_open(&wm, fc, long_title, content[2]);

	check(c && wm_find(&wm, c)->title[WM_TITLE_MAX] == '\0' &&
		  wm_find(&wm, c)->title[WM_TITLE_MAX - 1] == long_title[WM_TITLE_MAX - 1],
	      "open: a long title not cut");
	redraw_damage(&wm);
	check(matches_model(&wm), "open: a narrow window drawn wrong");

	/* At most WM_MAX_WINDOWS. */
	u32 opened = 0;

	while (wm_open(&wm, (struct gfx_rect){0, 0, WM_MIN_W, WM_MIN_H}, "", content[2]))
		opened++;
	check(wm.count == WM_MAX_WINDOWS && opened == WM_MAX_WINDOWS - 2,
	      "open: more windows than slots");
	wm_draw(&wm, whole);
	check(matches_model(&wm), "windows: wrong with every slot used");
}

#define L POINTER_LEFT

static void test_pointer(void)
{
	struct wm wm;
	struct gfx_rect whole = {0, 0, SW, SH};
	struct gfx_rect fa = {20, 15, 150, 110}, fb = {58, 60, 200, 105};

	reset_surface();
	wm_init(&wm, &surf, DESK);
	wm.damage = on_damage;
	wm.damage_ctx = &wm;
	check(wm_focused(&wm) == 0 && wm_pointer(&wm, 10, 10, L) == 0 &&
		  wm_pointer(&wm, 10, 10, 0) == 0,
	      "pointer: something happened without windows");
	fill_content(0, fa);
	fill_content(1, fb);
	u32 a = wm_open(&wm, fa, "A", content[0]);
	u32 b = wm_open(&wm, fb, "B", content[1]);

	check(wm_focused(&wm) == b, "focus: not the newest window");
	wm_draw(&wm, whole);
	forget_damage();

	/* A press in a's content (not covered by b) focuses and raises a, no drag. */
	wm_pointer(&wm, 30, 80, 0);
	wm_pointer(&wm, 30, 80, L);
	check(wm_focused(&wm) == a && covers(damage_all, fa), "click: a not raised");
	wm_pointer(&wm, 60, 100, L);
	check(wm_find(&wm, a)->frame.x == 20 && wm_find(&wm, a)->frame.y == 15,
	      "click: the content dragged the window");
	wm_pointer(&wm, 60, 100, 0);
	redraw_damage(&wm);
	check(matches_model(&wm), "click: drawn wrong");

	/* Drag b by its title bar: it comes to the top and follows by the same amount. */
	wm_pointer(&wm, 200, 70, L);
	check(wm_focused(&wm) == b, "drag: b not raised");
	wm_pointer(&wm, 190, 80, L);
	wm_pointer(&wm, 170, 90, L);
	check(wm_find(&wm, b)->frame.x == 28 && wm_find(&wm, b)->frame.y == 80,
	      "drag: b not moved by the pointer's movement");
	wm_pointer(&wm, 170, 90, 0);
	wm_pointer(&wm, 100, 120, 0);
	check(wm_find(&wm, b)->frame.x == 28 && wm_find(&wm, b)->frame.y == 80,
	      "drag: b still moving after the button was let go");
	redraw_damage(&wm);
	check(matches_model(&wm), "drag: drawn wrong");

	/* Dragged far away: its title bar stays on the surface. */
	struct gfx_rect t;

	wm_pointer(&wm, 150, 85, L);
	wm_pointer(&wm, -5000, -5000, L);
	t = wm_find(&wm, b)->frame;
	check(t.y == 0 && t.x + t.w == WM_KEEP_VISIBLE, "drag: lost past the top left");
	wm_pointer(&wm, 30000, 30000, L);
	t = wm_find(&wm, b)->frame;
	check(t.y == SH - WM_TITLE_H && t.x == SW - WM_KEEP_VISIBLE,
	      "drag: lost past the bottom right");
	wm_pointer(&wm, 30000, 30000, 0);
	redraw_damage(&wm);
	check(matches_model(&wm), "drag: drawn wrong at the edges");
	check(wm_move(&wm, b, 58, 60), "drag: move back refused");

	/* The close button: a click on it is reported; let go elsewhere, nothing. */
	s32 cx = 58 + 12 + WM_BUTTON_D / 2, cy = 60 + WM_TITLE_H / 2;

	wm_pointer(&wm, cx, cy, L);
	check(wm_pointer(&wm, cx + 1, cy, 0) == b, "close: a click not reported");
	check(wm_find(&wm, b) != NULL, "close: closed without the caller deciding");
	wm_pointer(&wm, cx, cy, L);
	wm_pointer(&wm, cx + 40, cy + 40, L);
	check(wm_pointer(&wm, cx + 40, cy + 40, 0) == 0, "close: let go elsewhere still clicked");
	check(wm_find(&wm, b)->frame.x == 58, "close: pressing the button dragged the window");
	/* Pressed elsewhere, let go on the button: no click. */
	wm_pointer(&wm, cx + 60, cy, L);
	wm_pointer(&wm, 58 + 60, 60 + 20, L);
	wm_pointer(&wm, cx, cy, L);
	check(wm_pointer(&wm, cx, cy, 0) == 0, "close: a drag ending on the button clicked");
	wm_move(&wm, b, 58, 60);

	/* Other buttons, and a press on the desktop dragged over a window, do nothing. */
	u32 top = wm_focused(&wm);

	wm_pointer(&wm, 30, 30, POINTER_RIGHT);
	wm_pointer(&wm, 90, 40, POINTER_RIGHT);
	check(wm_find(&wm, a)->frame.x == 20 && wm_focused(&wm) == top,
	      "pointer: the right button acted");
	wm_pointer(&wm, 30, 30, 0);
	wm_pointer(&wm, 5, 170, L);
	wm_pointer(&wm, 30, 20, L);
	check(wm_find(&wm, a)->frame.x == 20 && wm_focused(&wm) == top,
	      "pointer: a press on the desktop acted on a window");
	wm_pointer(&wm, 30, 20, 0);

	/* A window closed while dragged: the drag ends quietly. */
	wm_pointer(&wm, 100, 20, L);
	check(wm_focused(&wm) == a, "drag: a not taken");
	wm_close(&wm, a);
	wm_pointer(&wm, 120, 40, L);
	wm_pointer(&wm, 120, 40, 0);
	redraw_damage(&wm);
	check(matches_model(&wm), "drag: wrong after closing the dragged window");
}

int main(void)
{
	test_holds();
	test_windows();
	test_pointer();
	if (failures) {
		printf("wm_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("wm_test: all passed");
	return 0;
}
