/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the UEFI device path walk (boot/uefi/devpath.c): the GPT partition of a
 * typical boot path is found, and paths without one, damaged paths and paths reaching
 * past their end are refused.
 */

#include "arch/x86_64/devpath.h"

int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("devpath_test: FAILED: %s\n", what);
		failures++;
	}
}

/* PciRoot(0)/Pci(2,0)/USB(1,0)/HD(1,GPT,<guid>,0x800,0x1f000), then the end node. */
static const u8 usb_path[] = {
    2,	  1,	12,   0,    0xd0, 0x41, 0x03, 0x0a, 0,	  0,	0,    0, /* ACPI PciRoot */
    1,	  1,	6,    0,    0,	  2,					 /* PCI */
    3,	  5,	6,    0,    1,	  0,					 /* USB */
    4,	  1,	42,   0,    1,	  0,	0,    0,			 /* hard drive, #1 */
    0,	  8,	0,    0,    0,	  0,	0,    0,			 /* start */
    0,	  0xf0, 1,    0,    0,	  0,	0,    0,			 /* size */
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc,
    0xdd, 0xee, 0xff, 0x00, 2,	  2, /* GPT, GUID */
    0x7f, 0xff, 4,    0,	     /* end */
};
#define HD_AT  24u
#define END_AT (HD_AT + 42u)

static u8 path[sizeof(usb_path) + 64];

static bool find(u32 n, u8 *guid)
{
	return devpath_gpt_partition(path, n, guid);
}

static void load(void)
{
	for (u32 i = 0; i < sizeof(path); i++)
		path[i] = i < sizeof(usb_path) ? usb_path[i] : 0x7f;
}

int main(void)
{
	u8 g[16] = {0};
	bool ok;

	load();
	ok = find(sizeof(usb_path), g) && g[0] == 0x11 && g[15] == 0x00 && g[7] == 0x88;
	check(ok, "the GPT partition of a USB boot path");
	check(find(DEVPATH_MAX_BYTES, g), "a larger limit stops at the end node");

	ok = true;
	for (u32 n = 0; n < sizeof(usb_path); n++)
		ok &= !find(n, g);
	check(ok, "no truncated path is accepted");

	load();
	path[HD_AT + 40] = 1; /* MBR partition format */
	check(!find(sizeof(usb_path), g), "an MBR partition");
	load();
	path[HD_AT + 41] = 1; /* MBR signature type */
	check(!find(sizeof(usb_path), g), "an MBR signature");
	/* A hard drive node of 40 bytes, followed by a valid node whose first bytes (2, 2)
	 * would read as "GPT, GUID" if the short node were taken as 42 bytes long. */
	load();
	path[HD_AT + 2] = 40;
	const u8 tail[] = {2, 2, 4, 0, 0x7f, 0xff, 4, 0};

	for (u32 i = 0; i < sizeof(tail); i++)
		path[HD_AT + 40 + i] = tail[i];
	check(!find(HD_AT + 40 + sizeof(tail), g), "a hard drive node that is too short");
	load();
	path[12 + 2] = 0; /* PCI node of length 0 */
	check(!find(sizeof(usb_path), g), "a node of length 0 (would loop forever)");
	load();
	path[12 + 2] = 3;
	check(!find(sizeof(usb_path), g), "a node shorter than its header");
	load();
	path[END_AT + 2] = 5; /* the end node reaching past the path */
	check(!find(sizeof(usb_path), g), "an end node longer than the path");
	load();
	path[END_AT + 1] = 0x01; /* end of one instance only, then nothing */
	check(!find(sizeof(usb_path), g), "no end-of-path node");
	load();
	path[HD_AT] = 3; /* not a media node */
	check(!find(sizeof(usb_path), g), "a path without a hard drive node");

	/* A path longer than the limit: 4-byte nodes up to past 4096 bytes, then the hard
	 * drive node and the end node. It must not be walked that far. */
	static u8 longpath[DEVPATH_MAX_BYTES + 128];
	u32 at = 0;

	while (at < DEVPATH_MAX_BYTES) {
		const u8 node[4] = {3, 5, 4, 0};

		for (u32 i = 0; i < 4; i++)
			longpath[at + i] = node[i];
		at += 4;
	}
	for (u32 i = HD_AT; i < sizeof(usb_path); i++)
		longpath[at + i - HD_AT] = usb_path[i];
	check(!devpath_gpt_partition(longpath, sizeof(longpath), g),
	      "a path longer than the limit is not walked to its end");

	/* Every value in every byte: never a GUID that is not inside the path. */
	bool sane = true;

	for (u32 at = 0; at < sizeof(usb_path); at++)
		for (u32 v = 0; v < 256; v++) {
			load();
			path[at] = (u8)v;
			u8 h[16] = {0};

			if (find(sizeof(usb_path), h))
				sane &= h[0] != 0x7f || h[15] != 0x7f;
		}
	check(sane, "no changed byte reads a GUID from past the path");

	if (failures) {
		printf("devpath_test: %d failures\n", failures);
		return 1;
	}
	printf("devpath_test: all passed\n");
	return 0;
}
