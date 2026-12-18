/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the font (lib/font.c) and the framebuffer text console (kernel/fbcon.c)
 * on a framebuffer in memory, run by tests/fbcon_test.sh:
 *   fbcon_test                      run the tests
 *   fbcon_test render OUT W H LINE...  draw LINEs on a W x H console and save it as a PPM,
 *                                   the reference tests/boot_test.sh compares the
 *                                   kernel's screen with.
 */

#include "fb.h"
#include "fbcon.h"
#include "lib/font.h"
#include "lib/string.h"

/* The few host libc/POSIX functions used, declared by hand so no host headers clash with ours. */
struct host_file; /* the C library's FILE, used only through pointers */
int puts(const char *s);
int printf(const char *fmt, ...);
int sprintf(char *buf, const char *fmt, ...);
void *calloc(unsigned long n, unsigned long size);
struct host_file *fopen(const char *path, const char *mode);
unsigned long fwrite(const void *buf, unsigned long size, unsigned long n, struct host_file *f);
int fclose(struct host_file *f);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

static struct fb make_fb(u32 w, u32 h)
{
	struct fb fb = {.width = w, .height = h, .stride = w * FB_BYTES_PER_PIXEL};

	fb.base = (uptr)calloc((unsigned long)w * h, FB_BYTES_PER_PIXEL);
	return fb;
}

static u32 pixel(const struct fb *fb, u32 x, u32 y)
{
	return *(const u32 *)(fb->base + (uptr)y * fb->stride + (uptr)x * FB_BYTES_PER_PIXEL);
}

/* Cell (col, row) of con shows exactly character c, at con's scale. */
static bool cell_shows(const struct fbcon *con, u32 col, u32 row, char c)
{
	u32 sc = con->scale, cw = FBCON_CELL_W(sc), ch = FBCON_CELL_H(sc);

	for (u32 y = 0; y < ch; y++)
		for (u32 x = 0; x < cw; x++) {
			u32 fy = y / sc;
			bool on = fy >= 1 && fy <= FONT_HEIGHT && font_pixel(c, x / sc, fy - 1);
			u32 want = on ? FBCON_FG : FBCON_BG;

			if (pixel(con->fb, col * cw + x, row * ch + y) != want)
				return false;
		}
	return true;
}

static void puts_con(struct fbcon *con, const char *s)
{
	while (*s)
		fbcon_putc(con, *s++);
}

static void test_font(void)
{
	/* Every printable glyph has ink, stays in its box, and differs from every other. */
	for (int c = FONT_FIRST + 1; c <= FONT_LAST; c++) {
		bool ink = false;

		for (u32 y = 0; y < FONT_HEIGHT; y++)
			for (u32 x = 0; x < FONT_WIDTH; x++)
				ink = ink || font_pixel((char)c, x, y);
		if (!ink) {
			printf("font: '%c' has no pixels\n", c);
			failures++;
		}
		for (int d = FONT_FIRST; d < c; d++) {
			bool same = true;

			for (u32 y = 0; y < FONT_HEIGHT; y++)
				for (u32 x = 0; x < FONT_WIDTH; x++)
					same = same && font_pixel((char)c, x, y) ==
							   font_pixel((char)d, x, y);
			if (same) {
				printf("font: '%c' and '%c' look the same\n", c, d);
				failures++;
			}
		}
	}
	for (u32 y = 0; y < FONT_HEIGHT; y++)
		for (u32 x = 0; x < FONT_WIDTH; x++)
			check(!font_pixel(' ', x, y), "font: space has pixels");
	check(!font_pixel('A', FONT_WIDTH, 0) && !font_pixel('A', 0, FONT_HEIGHT),
	      "font: pixel outside the glyph is set");
	/* Capitals and digits sit on the baseline: nothing in the descender row. */
	for (const char *s = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"; *s; s++)
		for (u32 x = 0; x < FONT_WIDTH; x++)
			check(!font_pixel(*s, x, FONT_HEIGHT - 1), "font: capital below baseline");
	check(font_pixel('g', 1, FONT_HEIGHT - 1), "font: g has no descender");
	check(font_pixel('\x01', 0, 0) && font_pixel((char)0xe9, 0, 0),
	      "font: a character without a glyph is not drawn as a box");
}

static void test_console(void)
{
	/* 4 x 3 cells, plus a strip right and below that no cell covers (a screen this
	 * small uses scale 1). */
	struct fb fb = make_fb(4 * FBCON_CELL_W(1) + 5, 3 * FBCON_CELL_H(1) + 3);
	static char cells[12];
	struct fbcon con;

	check(fbcon_cells_needed(&fb) == 12, "console: wrong cell count");
	check(!fbcon_init(&con, &fb, cells, 11), "console: started with too few cells");
	check(fbcon_init(&con, &fb, cells, 12) && con.scale == 1, "console: did not start");
	check(pixel(&fb, fb.width - 1, fb.height - 1) == FBCON_BG,
	      "console: the screen was not cleared");

	puts_con(&con, "Hi!");
	check(cell_shows(&con, 0, 0, 'H') && cell_shows(&con, 1, 0, 'i') &&
		  cell_shows(&con, 2, 0, '!') && cell_shows(&con, 3, 0, ' '),
	      "console: text drawn wrong");
	check(con.cx == 3 && con.cy == 0, "console: cursor wrong after text");

	/* A full line does not wrap until the next character. */
	fbcon_putc(&con, 'x');
	check(con.cx == 4 && con.cy == 0, "console: wrapped too early");
	fbcon_putc(&con, 'y');
	check(con.cx == 1 && con.cy == 1 && cell_shows(&con, 0, 1, 'y'),
	      "console: a full line did not wrap");

	fbcon_putc(&con, '\b');
	fbcon_putc(&con, 'z');
	check(cell_shows(&con, 0, 1, 'z'), "console: backspace did not move back");
	fbcon_putc(&con, '\r');
	check(con.cx == 0 && con.cy == 1, "console: carriage return wrong");
	fbcon_putc(&con, '\t');
	check(con.cx == 4 && cell_shows(&con, 0, 1, ' '), "console: tab wrong");

	/* Line 3, then one more: the text scrolls up by a line. */
	puts_con(&con, "\nabc\ndef");
	check(con.cy == 2 && cell_shows(&con, 0, 0, ' ') && cell_shows(&con, 0, 1, 'a') &&
		  cell_shows(&con, 2, 2, 'f') && cell_shows(&con, 3, 2, ' '),
	      "console: did not scroll");
	check(pixel(&fb, fb.width - 1, fb.height - 1) == FBCON_BG &&
		  pixel(&fb, fb.width - 1, 0) == FBCON_BG,
	      "console: drew outside its cells");

	/* Clearing empties every cell and the strips, and the cursor goes to the top left. */
	fbcon_clear(&con);
	bool blank = true;

	for (u32 y = 0; y < fb.height; y++)
		for (u32 x = 0; x < fb.width; x++)
			blank = blank && pixel(&fb, x, y) == FBCON_BG;
	for (usize i = 0; i < 12; i++)
		blank = blank && cells[i] == ' ';
	check(blank, "console: clear left text behind");
	check(con.cx == 0 && con.cy == 0, "console: cursor not at the top left after clear");
	fbcon_putc(&con, 'Q');
	check(cell_shows(&con, 0, 0, 'Q') && con.cx == 1 && con.cy == 0,
	      "console: text after clear not at the top left");
	/* The cells must stay emptied: a scroll redraws from them. */
	puts_con(&con, "\n\n\n");
	check(cell_shows(&con, 0, 0, ' ') && cell_shows(&con, 1, 1, ' '),
	      "console: old text came back after clear");
}

/* The text size follows the screen: common sizes, then every size the rule covers. */
static void test_scale(void)
{
	static const u32 sizes[][3] = {
	    {640, 480, 1},   {800, 600, 2},   {1024, 768, 2},	{1280, 800, 2},	 {1366, 768, 2},
	    {1920, 1080, 3}, {2560, 1440, 4}, {2880, 1800, 6},	{3840, 2160, 7}, {7680, 4320, 8},
	    {10, 10, 1},     {0, 0, 1},	      {100000, 300, 1},
	};

	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		if (fbcon_scale(sizes[i][0], sizes[i][1]) != sizes[i][2]) {
			printf("scale: %ux%u gives %u, expected %u\n", sizes[i][0], sizes[i][1],
			       fbcon_scale(sizes[i][0], sizes[i][1]), sizes[i][2]);
			failures++;
		}

	/* The scale chosen holds the minimum text, and the next one up would not. */
	bool ok = true;

	for (u32 w = 0; w <= 8000 && ok; w += 37)
		for (u32 h = 0; h <= 5000 && ok; h += 29) {
			u32 s = fbcon_scale(w, h);
			bool fits = w / FBCON_CELL_W(s) >= FBCON_MIN_COLS &&
				    h / FBCON_CELL_H(s) >= FBCON_MIN_ROWS;
			bool next = s < FBCON_SCALE_MAX &&
				    w / FBCON_CELL_W(s + 1) >= FBCON_MIN_COLS &&
				    h / FBCON_CELL_H(s + 1) >= FBCON_MIN_ROWS;

			ok = s >= 1 && s <= FBCON_SCALE_MAX && (fits || s == 1) && !next;
			if (!ok)
				printf("scale: %ux%u gives %u\n", w, h, s);
		}
	check(ok, "scale: not the largest that holds the minimum text");

	/* A 1920x1080 console draws its text three times the font's size. */
	struct fb fb = make_fb(1920, 1080);
	usize n = fbcon_cells_needed(&fb);
	char *cells = calloc(n, 1);
	struct fbcon con;

	check(n == (1920 / 18) * (1080 / 30) && fbcon_cols(&fb) == 106 && fbcon_rows(&fb) == 36,
	      "scale: wrong cells on a 1920x1080 screen");
	check(fbcon_init(&con, &fb, cells, n) && con.scale == 3, "scale: 1920x1080 not at 3");
	puts_con(&con, "Wyrm\n\tg~");
	check(cell_shows(&con, 0, 0, 'W') && cell_shows(&con, 3, 0, 'm') &&
		  cell_shows(&con, 8, 1, 'g') && cell_shows(&con, 9, 1, '~') &&
		  cell_shows(&con, 105, 35, ' '),
	      "scale: text drawn wrong at scale 3");
}

/* Draw lines on a w x h console and write the screen as a binary PPM. */
static int render(const char *path, u32 w, u32 h, int nlines, char **lines)
{
	struct fb fb = make_fb(w, h);
	usize n = fbcon_cells_needed(&fb);
	char *cells = calloc(n ? n : 1, 1);
	struct fbcon con;

	if (!fb.base || !cells || !fbcon_init(&con, &fb, cells, n))
		return 1;
	for (int i = 0; i < nlines; i++) {
		if (i > 0)
			fbcon_putc(&con, '\n');
		puts_con(&con, lines[i]);
	}

	struct host_file *f = fopen(path, "wb");
	char header[64];
	int len = sprintf(header, "P6\n%u %u\n255\n", w, h);
	u8 *rgb = calloc((unsigned long)w * h, 3);

	if (!f || !rgb)
		return 1;
	for (u32 y = 0; y < h; y++)
		for (u32 x = 0; x < w; x++) {
			u32 p = pixel(&fb, x, y);
			u8 *o = rgb + ((usize)y * w + x) * 3;

			o[0] = (u8)(p >> 16);
			o[1] = (u8)(p >> 8);
			o[2] = (u8)p;
		}
	bool ok = fwrite(header, 1, (unsigned long)len, f) == (unsigned long)len &&
		  fwrite(rgb, 3, (unsigned long)w * h, f) == (unsigned long)w * h;

	return fclose(f) == 0 && ok ? 0 : 1;
}

static bool str_equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static u32 number(const char *s)
{
	u32 v = 0;

	while (*s >= '0' && *s <= '9')
		v = v * 10 + (u32)(*s++ - '0');
	return v;
}

int main(int argc, char **argv)
{
	if (argc >= 5 && str_equal(argv[1], "render"))
		return render(argv[2], number(argv[3]), number(argv[4]), argc - 5, argv + 5);

	test_font();
	test_console();
	test_scale();
	if (failures) {
		printf("fbcon_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("fbcon_test: all passed");
	return 0;
}
