/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the boot screen mode choice (boot/uefi/screenmode.c), run by
 * tests/screenmode_test.sh: EDID blocks built here field by field (E-EDID 1.4), valid
 * and broken, and mode lists as firmware reports them.
 */

#include "screenmode.h"

int puts(const char *s);
int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

/* Set the checksum byte so the 128-byte block adds up to 0. */
static void fix_sum(u8 *e)
{
	u8 sum = 0;

	for (int i = 0; i < 127; i++)
		sum = (u8)(sum + e[i]);
	e[127] = (u8)(0x100 - sum);
}

/* A valid base block whose preferred timing is w x h (blanking values typical, unused). */
static void make_edid(u8 *e, u32 w, u32 h)
{
	static const u8 header[8] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};

	for (int i = 0; i < 256; i++)
		e[i] = 0;
	for (int i = 0; i < 8; i++)
		e[i] = header[i];
	e[18] = 1; /* EDID 1.4 */
	e[19] = 4;
	u8 *d = e + 54;

	d[0] = 0x02; /* pixel clock 148.50 MHz: 14850 x 10 kHz */
	d[1] = 0x3a;
	d[2] = (u8)w;
	d[3] = 0x18; /* horizontal blanking 280, low bits */
	d[4] = (u8)((w >> 8) << 4 | 0x1);
	d[5] = (u8)h;
	d[6] = 0x2d; /* vertical blanking 45 */
	d[7] = (u8)((h >> 8) << 4);
	fix_sum(e);
}

static bool size_is(const u8 *e, u32 len, u32 w, u32 h)
{
	u32 gw = 0, gh = 0;

	return screenmode_edid_size(e, len, &gw, &gh) && gw == w && gh == h;
}

static void test_edid(void)
{
	static u8 e[256];
	u32 w = 7, h = 7;

	static const u32 sizes[][2] = {{1920, 1080}, {2560, 1440}, {3840, 2160},
				       {1366, 768},  {4095, 4095}, {640, 480}};

	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		make_edid(e, sizes[i][0], sizes[i][1]);
		if (!size_is(e, 128, sizes[i][0], sizes[i][1])) {
			printf("edid: %ux%u not read\n", sizes[i][0], sizes[i][1]);
			failures++;
		}
	}
	make_edid(e, 1920, 1080);
	check(size_is(e, 256, 1920, 1080), "edid: an extension block after it refused");
	check(!screenmode_edid_size(e, 127, &w, &h), "edid: a short block accepted");
	check(!screenmode_edid_size(NULL, 128, &w, &h), "edid: no EDID accepted");

	e[3] = 0xfe; /* header broken (checksum made right again) */
	fix_sum(e);
	check(!screenmode_edid_size(e, 128, &w, &h), "edid: a bad header accepted");

	make_edid(e, 1920, 1080);
	e[100] ^= 0x01; /* any byte changed: the checksum no longer matches */
	check(!screenmode_edid_size(e, 128, &w, &h), "edid: a bad checksum accepted");

	make_edid(e, 1920, 1080);
	e[54] = e[55] = 0; /* the first descriptor is a display descriptor, not a timing */
	fix_sum(e);
	check(!screenmode_edid_size(e, 128, &w, &h), "edid: a display descriptor read as size");

	make_edid(e, 0, 1080);
	check(!screenmode_edid_size(e, 128, &w, &h), "edid: a zero width accepted");
	make_edid(e, 1920, 0);
	check(!screenmode_edid_size(e, 128, &w, &h), "edid: a zero height accepted");
	check(w == 7 && h == 7, "edid: the size changed on failure");
}

static void test_pick(void)
{
	static const struct screenmode modes[] = {
	    {640, 480, true},	{800, 600, true},	    {1280, 800, true},	{1920, 1080, false},
	    {1920, 1080, true}, {2560, 1440, true},	    {3840, 2160, true}, {5120, 2880, true},
	    {2560, 1440, true}, {0x10000u, 0x10000u, true}, /* 2^32 pixels: wraps to 0 in 32 bits */
	};
	u32 n = sizeof(modes) / sizeof(modes[0]);

	check(screenmode_pick(modes, n, 2, 1920, 1080) == 4,
	      "pick: not the usable mode of the display's size");
	check(screenmode_pick(modes, n, 2, 2560, 1440) == 5, "pick: not the first match");
	check(screenmode_pick(modes, n, 8, 2560, 1440) == SCREENMODE_KEEP,
	      "pick: switched although the current mode is the display's size");
	check(screenmode_pick(modes, n, 2, 3840, 2160) == 6, "pick: 4K refused");
	check(screenmode_pick(modes, n, 2, 5120, 2880) == SCREENMODE_KEEP,
	      "pick: a mode above the pixel limit chosen");
	check(screenmode_pick(modes, n, 2, 1600, 900) == SCREENMODE_KEEP,
	      "pick: a mode of another size chosen");
	check(screenmode_pick(modes, n, 2, 0, 0) == SCREENMODE_KEEP,
	      "pick: chose a mode for an unknown display");
	check(screenmode_pick(modes, 3, 2, 1920, 1080) == SCREENMODE_KEEP,
	      "pick: looked past the mode count");
	check(screenmode_pick(modes, n, 0xffffffffu, 1920, 1080) == 4,
	      "pick: a current mode past the list mishandled");
	check(screenmode_pick(modes, 0, 0, 1920, 1080) == SCREENMODE_KEEP,
	      "pick: chose from an empty list");
	check(screenmode_pick(modes, n, 2, 0x10000u, 0x10000u) == SCREENMODE_KEEP,
	      "pick: the pixel limit overflowed");
}

int main(void)
{
	test_edid();
	test_pick();
	if (failures) {
		printf("screenmode_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("screenmode_test: all passed");
	return 0;
}
