/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the 2D drawing library (lib/gfx.c, and text from lib/gfx_text.c), run
 * by tests/gfx_test.sh. Every
 * surface sits inside a larger buffer filled with a guard value, so a write outside the
 * surface or its clip rectangle is caught, and results are compared pixel by pixel with
 * a simple model.
 */

#include "lib/gfx.h"

/* The few host libc functions used, declared by hand so no host headers clash with ours. */
int puts(const char *s);
int printf(const char *fmt, ...);
void *calloc(unsigned long n, unsigned long size);
void free(void *p);

#define GUARD 0xdeadbeefu
#define PAD   8 /* guard pixels on every side, and extra stride */

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

/* A w x h surface inside a buffer with PAD guard pixels around it. */
struct test_surface {
	struct gfx_surface s;
	u32 *buf;
	u32 bw, bh;
};

static struct test_surface make(u32 w, u32 h, u32 fill)
{
	struct test_surface t;

	t.bw = w + 3 * PAD; /* left pad, right pad, and the stride's extra */
	t.bh = h + 2 * PAD;
	t.buf = calloc((unsigned long)t.bw * t.bh, sizeof(u32));
	for (u32 i = 0; i < t.bw * t.bh; i++)
		t.buf[i] = GUARD;
	t.s.pixels = t.buf + PAD * t.bw + PAD;
	t.s.width = w;
	t.s.height = h;
	t.s.stride = t.bw;
	for (u32 y = 0; y < h; y++)
		for (u32 x = 0; x < w; x++)
			t.s.pixels[y * t.bw + x] = fill;
	return t;
}

static u32 at(const struct test_surface *t, s32 x, s32 y)
{
	return t->s.pixels[(usize)y * t->s.stride + (usize)x];
}

/* Every pixel outside the surface still holds the guard. */
static bool guards_intact(const struct test_surface *t)
{
	for (u32 y = 0; y < t->bh; y++)
		for (u32 x = 0; x < t->bw; x++) {
			bool in =
			    y >= PAD && y < PAD + t->s.height && x >= PAD && x < PAD + t->s.width;

			if (!in && t->buf[y * t->bw + x] != GUARD)
				return false;
		}
	return true;
}

static bool in_rect(struct gfx_rect r, s64 x, s64 y)
{
	return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y && x < (s64)r.x + r.w &&
	       y < (s64)r.y + r.h;
}

static struct gfx_rect R(s32 x, s32 y, s32 w, s32 h) {
	struct gfx_rect r = {x, y, w, h};

	return r;
}

static bool
rect_is(struct gfx_rect r, s32 x, s32 y, s32 w, s32 h)
{
	return r.x == x && r.y == y && r.w == w && r.h == h;
}

static void test_intersect(void)
{
	check(rect_is(gfx_rect_intersect(R(0, 0, 10, 10), R(5, 5, 10, 10)), 5, 5, 5, 5),
	      "intersect: overlap wrong");
	check(gfx_rect_empty(gfx_rect_intersect(R(0, 0, 10, 10), R(10, 0, 5, 5))),
	      "intersect: touching rectangles share a pixel");
	check(gfx_rect_empty(gfx_rect_intersect(R(0, 0, 10, 10), R(2, 2, 0, 5))),
	      "intersect: an empty rectangle shares pixels");
	check(gfx_rect_empty(gfx_rect_intersect(R(0, 0, -5, 10), R(-10, 0, 20, 5))),
	      "intersect: a negative width counted");
	/* x + w past the s32 range must not wrap around. */
	check(
	    rect_is(gfx_rect_intersect(R(0x7ffffff0, 0, 0x7fffffff, 10), R(0x7ffffff8, 0, 100, 10)),
		    0x7ffffff8, 0, 100, 10),
	    "intersect: overflow past the s32 limit");
	check(rect_is(gfx_rect_intersect(R(0x7ffffff0, 0, 0x7fffffff, 10), R(0, 0, 0x7fffffff, 10)),
		      0x7ffffff0, 0, 0xf, 10),
	      "intersect: wrapped near the s32 limit");
	check(rect_is(gfx_rect_intersect(R(-0x7fffffff - 1, -5, 0x7fffffff, 20), R(-3, 0, 6, 6)),
		      -3, 0, 2, 6),
	      "intersect: far left wrong");
}

/* The model's fill: pixel set iff in r, clip and the surface. */
static void test_fill(void)
{
	struct test_surface t = make(20, 15, 0);
	struct gfx_rect clip = R(2, 3, 12, 9);
	struct gfx_rect r = R(-4, 5, 30, 4);
	bool ok = true;

	gfx_fill_rect(&t.s, clip, r, 0x123456);
	for (s32 y = 0; y < 15; y++)
		for (s32 x = 0; x < 20; x++) {
			bool want = in_rect(r, x, y) && in_rect(clip, x, y);

			ok = ok && at(&t, x, y) == (want ? 0x123456u : 0u);
		}
	check(ok, "fill: wrong pixels");
	check(guards_intact(&t), "fill: wrote outside the surface");

	/* A clip and rectangle far beyond the surface, and huge sizes: nothing outside. */
	gfx_fill_rect(&t.s, R(-0x7fffffff - 1, -0x7fffffff - 1, 0x7fffffff, 0x7fffffff),
		      R(-100, -100, 0x7fffffff, 0x7fffffff), 0xff);
	check(at(&t, 0, 0) == 0, "fill: a clip ending left of the surface drew");
	gfx_fill_rect(&t.s, R(-0x40000000, -0x40000000, 0x7fffffff, 0x7fffffff),
		      R(-100, -100, 0x7fffffff, 0x7fffffff), 0xff);
	check(guards_intact(&t), "fill: a huge rectangle wrote outside the surface");
	check(at(&t, 0, 0) == 0xff && at(&t, 19, 14) == 0xff, "fill: huge clip wrong");
	free(t.buf);
}

static s64 abs64(s64 v)
{
	return v < 0 ? -v : v;
}

/* Count the set pixels and check each lies within half a pixel of the ideal line, one
 * per step along the longer axis, both ends included. */
static bool line_ok(const struct test_surface *t, s32 x0, s32 y0, s32 x1, s32 y1, u32 c)
{
	s64 dx = (s64)x1 - x0, dy = (s64)y1 - y0;
	s64 steps = abs64(dx) > abs64(dy) ? abs64(dx) : abs64(dy);
	s64 count = 0;

	for (s32 y = 0; y < (s32)t->s.height; y++)
		for (s32 x = 0; x < (s32)t->s.width; x++) {
			if (at(t, x, y) != c)
				continue;
			count++;
			/* Twice the distance from the ideal line, along the shorter axis. */
			s64 cross = abs64(((s64)y - y0) * dx - ((s64)x - x0) * dy);

			if (2 * cross > steps)
				return false;
			bool in_box = x >= (x0 < x1 ? x0 : x1) && x <= (x0 > x1 ? x0 : x1) &&
				      y >= (y0 < y1 ? y0 : y1) && y <= (y0 > y1 ? y0 : y1);

			if (!in_box)
				return false;
		}
	return count == steps + 1 && at(t, x0, y0) == c && at(t, x1, y1) == c;
}

static void test_line(void)
{
	static const s32 ends[][4] = {
	    {0, 0, 0, 0},   {1, 1, 18, 1}, {3, 13, 3, 2},   {0, 0, 14, 14},
	    {19, 0, 0, 14}, {2, 3, 17, 9}, {17, 9, 2, 3},   {5, 1, 8, 14},
	    {8, 14, 5, 1},  {0, 7, 19, 8}, {10, 14, 11, 0}, {19, 14, 0, 0},
	};

	for (usize i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
		struct test_surface t = make(20, 15, 0);
		const s32 *e = ends[i];

		check(gfx_line(&t.s, gfx_surface_rect(&t.s), e[0], e[1], e[2], e[3], 7),
		      "line: refused a line in range");
		if (!line_ok(&t, e[0], e[1], e[2], e[3], 7)) {
			printf("line %d,%d-%d,%d: ", e[0], e[1], e[2], e[3]);
			check(false, "wrong pixels");
		}
		check(guards_intact(&t), "line: wrote outside the surface");
		free(t.buf);
	}

	/* Clipped: exactly the unclipped line's pixels inside the clip. */
	struct test_surface full = make(40, 30, 0), cut = make(40, 30, 0);
	struct gfx_rect clip = R(7, 4, 15, 13);
	bool same = true;

	gfx_line(&full.s, gfx_surface_rect(&full.s), -50, -20, 60, 45, 9);
	gfx_line(&cut.s, clip, -50, -20, 60, 45, 9);
	for (s32 y = 0; y < 30; y++)
		for (s32 x = 0; x < 40; x++)
			same =
			    same && at(&cut, x, y) == (in_rect(clip, x, y) ? at(&full, x, y) : 0u);
	check(same, "line: clipping changed the line");
	check(guards_intact(&full) && guards_intact(&cut), "line: wrote outside when clipped");

	/* Out of range: refused, nothing drawn. At the limit: drawn, nothing outside. */
	struct test_surface t = make(20, 15, 0);

	check(!gfx_line(&t.s, gfx_surface_rect(&t.s), 0, 0, GFX_COORD_MAX + 1, 5, 3),
	      "line: accepted a coordinate past the limit");
	check(!gfx_line(&t.s, gfx_surface_rect(&t.s), -0x7fffffff - 1, 0, 5, 5, 3),
	      "line: accepted the smallest s32");
	check(at(&t, 0, 0) == 0, "line: a refused line drew");
	check(gfx_line(&t.s, gfx_surface_rect(&t.s), -GFX_COORD_MAX, -GFX_COORD_MAX, GFX_COORD_MAX,
		       GFX_COORD_MAX, 3),
	      "line: refused a line at the limit");
	check(at(&t, 0, 0) == 3 && at(&t, 14, 14) == 3 && guards_intact(&t),
	      "line: a long line drew wrong");
	free(full.buf);
	free(cut.buf);
	free(t.buf);
}

static void test_blit(void)
{
	struct test_surface src = make(6, 5, 0);

	for (s32 y = 0; y < 5; y++)
		for (s32 x = 0; x < 6; x++)
			src.s.pixels[(usize)y * src.s.stride + (usize)x] = (u32)(0x100 * y + x + 1);
	/* Pixels with value 3 are transparent for gfx_blit_key. */
	struct gfx_rect src_r = R(-2, 1, 7, 9); /* cut to 0,1 5x4 of src */
	struct gfx_rect clip = R(1, 1, 7, 6);
	s32 px = -1, py = 2;

	for (int keyed = 0; keyed < 2; keyed++) {
		struct test_surface dst = make(10, 8, 0xaa);
		bool ok = true;

		if (keyed)
			gfx_blit_key(&dst.s, clip, px, py, &src.s, src_r, 0x103);
		else
			gfx_blit(&dst.s, clip, px, py, &src.s, src_r);
		for (s32 y = 0; y < 8; y++)
			for (s32 x = 0; x < 10; x++) {
				/* The src pixel landing here: src_r's top left goes to (px, py). */
				s64 sx = (s64)x - px + src_r.x, sy = (s64)y - py + src_r.y;
				u32 want = 0xaa;

				if (in_rect(clip, x, y) && in_rect(src_r, sx, sy) &&
				    in_rect(R(0, 0, 6, 5), sx, sy)) {
					u32 v = (u32)(0x100 * sy + sx + 1);

					if (!(keyed && v == 0x103))
						want = v;
				}
				ok = ok && at(&dst, x, y) == want;
			}
		check(ok, keyed ? "blit_key: wrong pixels" : "blit: wrong pixels");
		check(guards_intact(&dst), "blit: wrote outside the surface");

		/* Positions and source rectangles far out: nothing outside, no wrap. */
		gfx_blit(&dst.s, gfx_surface_rect(&dst.s), 0x7fffffff, 0x7fffffff, &src.s,
			 R(-0x7fffffff - 1, -0x7fffffff - 1, 0x7fffffff, 0x7fffffff));
		gfx_blit(&dst.s, gfx_surface_rect(&dst.s), -0x7fffffff - 1, 3, &src.s,
			 R(0x7ffffff0, 0, 0x7fffffff, 5));
		check(guards_intact(&dst), "blit: far positions wrote outside the surface");
		free(dst.buf);
	}
	check(guards_intact(&src), "blit: changed the source's guards");
	free(src.buf);
}

/* Random rectangles and clips against the model. */
static u32 seed = 12345;

static s32 rnd(s32 lo, s32 hi)
{
	seed = seed * 1103515245u + 12345u;
	return lo + (s32)((seed >> 8) % (u32)(hi - lo + 1));
}

static void test_random(void)
{
	bool ok = true;

	for (int n = 0; n < 2000 && ok; n++) {
		struct test_surface t = make(13, 11, 0);
		struct gfx_rect clip = R(rnd(-20, 20), rnd(-20, 20), rnd(-5, 30), rnd(-5, 30));
		struct gfx_rect r = R(rnd(-20, 20), rnd(-20, 20), rnd(-5, 30), rnd(-5, 30));

		gfx_fill_rect(&t.s, clip, r, 5);
		for (s32 y = 0; y < 11; y++)
			for (s32 x = 0; x < 13; x++)
				ok = ok && at(&t, x, y) ==
					       (in_rect(r, x, y) && in_rect(clip, x, y) ? 5u : 0u);
		s32 x0 = rnd(-30, 40), y0 = rnd(-30, 40), x1 = rnd(-30, 40), y1 = rnd(-30, 40);

		gfx_line(&t.s, clip, x0, y0, x1, y1, 6);
		ok = ok && guards_intact(&t);
		free(t.buf);
	}
	check(ok, "random: fill or line wrong or outside the surface");
}

/* The model's text: the pixel is the color iff it is in clip and inside the glyph square
 * of a set font pixel of one of the characters. */
static bool text_pixel(s64 px, s64 py, s64 x, s64 y, const char *s, usize len, u32 scale)
{
	s64 adv = GFX_TEXT_ADVANCE(scale), dx = px - x, dy = py - y;

	if (dx < 0 || dy < 0 || dy >= (s64)FONT_HEIGHT * scale)
		return false;
	s64 i = dx / adv, ox = dx % adv;

	return (u64)i < len && ox < (s64)FONT_WIDTH * scale &&
	       font_pixel(s[i], (u32)(ox / scale), (u32)(dy / scale));
}

static bool text_ok(const struct test_surface *t, struct gfx_rect clip, s32 x, s32 y, const char *s,
		    usize len, u32 scale, u32 color, u32 fill)
{
	for (s32 py = 0; py < (s32)t->s.height; py++)
		for (s32 px = 0; px < (s32)t->s.width; px++) {
			bool on = in_rect(clip, px, py) && text_pixel(px, py, x, y, s, len, scale);

			if (at(t, px, py) != (on ? color : fill))
				return false;
		}
	return guards_intact(t);
}

static void test_text(void)
{
	static const char hello[] = "Wyrm OS: Hi!\x01~";
	usize n = sizeof(hello) - 1;
	struct test_surface t = make(120, 40, 7);

	/* Exactly the glyphs' pixels, in the color, at every scale that fits. */
	for (u32 scale = 1; scale <= 4; scale++) {
		struct test_surface u = make(120, 40, 7);

		check(gfx_text(&u.s, gfx_surface_rect(&u.s), 2, 3, hello, n, scale, 0xff8800u),
		      "text: refused a good scale");
		if (!text_ok(&u, gfx_surface_rect(&u.s), 2, 3, hello, n, scale, 0xff8800u, 7)) {
			printf("text: wrong pixels at scale %u\n", scale);
			failures++;
		}
		free(u.buf);
	}
	/* A glyph's pixels and the gap: 'H' at scale 2 sets its left column, not the gap. */
	gfx_text(&t.s, gfx_surface_rect(&t.s), 0, 0, "H", 1, 2, 1);
	check(at(&t, 0, 0) == 1 && at(&t, 1, 1) == 1 && at(&t, 2, 0) == 7 && at(&t, 10, 0) == 7 &&
		  at(&t, 11, 0) == 7,
	      "text: 'H' drawn wrong");

	/* Bad scales draw nothing. */
	struct test_surface u = make(30, 20, 7);

	check(!gfx_text(&u.s, gfx_surface_rect(&u.s), 0, 0, "A", 1, 0, 1),
	      "text: scale 0 accepted");
	check(!gfx_text(&u.s, gfx_surface_rect(&u.s), 0, 0, "A", 1, GFX_TEXT_SCALE_MAX + 1, 1),
	      "text: a too-large scale accepted");
	check(text_ok(&u, R(0, 0, 0, 0), 0, 0, "", 0, 1, 1, 7), "text: a refused call drew");
	check(gfx_text(&u.s, gfx_surface_rect(&u.s), 0, 0, NULL, 0, 1, 1),
	      "text: an empty string refused");
	free(u.buf);
	free(t.buf);

	/* Far-out positions and a huge length: clipped, no wrap-around, quick. */
	static const s32 far[][2] = {{-0x7fffffff - 1, 0}, {0x7fffffff, 0},  {0, 0x7fffffff},
				     {0, -0x7fffffff - 1}, {-0x7ffffff0, 5}, {-50, -5}};
	static char many[4096];

	for (usize i = 0; i < sizeof(many); i++)
		many[i] = (char)(' ' + i % 95);
	for (unsigned i = 0; i < sizeof(far) / sizeof(far[0]); i++) {
		struct test_surface v = make(60, 30, 7);

		gfx_text(&v.s, gfx_surface_rect(&v.s), far[i][0], far[i][1], many, sizeof(many), 3,
			 2);
		if (!text_ok(&v, gfx_surface_rect(&v.s), far[i][0], far[i][1], many, sizeof(many),
			     3, 2, 7)) {
			printf("text: wrong at %d,%d\n", far[i][0], far[i][1]);
			failures++;
		}
		free(v.buf);
	}

	/* Random positions, clips, scales and strings against the model. */
	bool ok = true;

	for (int k = 0; k < 1000 && ok; k++) {
		struct test_surface v = make(37, 23, 7);
		struct gfx_rect clip = R(rnd(-10, 30), rnd(-10, 20), rnd(-5, 40), rnd(-5, 30));
		s32 x = rnd(-60, 40), y = rnd(-40, 25);
		u32 scale = (u32)rnd(1, 5);
		char str[9];
		usize len = (usize)rnd(0, 8);

		for (usize i = 0; i < len; i++)
			str[i] = (char)rnd(0, 130);
		gfx_text(&v.s, clip, x, y, str, len, scale, 3);
		ok = text_ok(&v, clip, x, y, str, len, scale, 3, 7);
		if (!ok)
			printf("text: random case %d wrong (at %d,%d, scale %u)\n", k, x, y, scale);
		free(v.buf);
	}
	check(ok, "text: random cases differ from the model");
}

int main(void)
{
	test_intersect();
	test_fill();
	test_line();
	test_blit();
	test_random();
	test_text();
	if (failures) {
		printf("gfx_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("gfx_test: all passed");
	return 0;
}
