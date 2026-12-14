/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the \_S5 search in ACPI Machine Language (lib/aml.c): the values are
 * found in the usual encodings, and AML that is cut short, not a Name definition, or
 * holds values outside SLP_TYP is refused. Then the device search: QEMU virt's virtio
 * devices (_HID "LNRO0005") with their registers and interrupts, and _CRS buffers that
 * are cut short, overrun or lack registers are skipped.
 */

#include "lib/aml.h"

int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("aml_test: FAILED: %s\n", what);
		failures++;
	}
}

/* Expect values a, b from aml, or (a < 0) a refusal. */
static void expect(const u8 *aml, u32 len, int a, int b, const char *what)
{
	u8 ta = 0xee, tb = 0xee;
	bool ok = aml_find_s5(aml, len, &ta, &tb);

	if (a < 0)
		check(!ok && ta == 0xee && tb == 0xee, what);
	else
		check(ok && ta == a && tb == b, what);
}

#define S5 '_', 'S', '5', '_'

/* Some code first, then Name (_S5_, Package (0x04) {0x05, 0x05, Zero, Zero}). */
static const u8 typical[] = {0x14, 0x08, 'F',  'O',  'O',  '_',	 0x00, 0xa4, 0x01, 0x00, 0x08,
			     S5,   0x12, 0x08, 0x04, 0x0a, 0x05, 0x0a, 0x07, 0x00, 0x00};

/*
 * Device (VRnn) as QEMU virt writes it: _HID "LNRO0005", _UID, _CCA, then _CRS with a
 * Memory32Fixed (0x0a000000 + 0x200 * n, 0x200 bytes) and an Interrupt (48 + n).
 */
#define HID_LNRO 0x08, '_', 'H', 'I', 'D', 0x0d, 'L', 'N', 'R', 'O', '0', '0', '0', '5', 0x00
#define VR(n)                                                                                      \
	0x5b, 0x82, 0x3a, 'V', 'R', '0', '0' + (n), HID_LNRO, 0x08, '_', 'U', 'I', 'D', 0x0a, (n), \
	    0x08, '_', 'C', 'C', 'A', 0x01, 0x08, '_', 'C', 'R', 'S', 0x11, 0x1a, 0x0a, 0x17,      \
	    0x86, 0x09, 0x00, 0x01, 0x00, 0x02 * (n), 0x00, 0x0a, 0x00, 0x02, 0x00, 0x00, 0x89,    \
	    0x06, 0x00, 0x01, 0x01, 48 + (n), 0x00, 0x00, 0x00, 0x79, 0x00

static const u8 two[] = {VR(0), VR(1)};

/* The same with its Memory32Fixed's length field made 0x20, past the buffer. */
static u8 overrun[sizeof(two)];

int main(void)
{
	expect(typical, sizeof(typical), 5, 7, "typical Name (_S5_, Package {5, 7, 0, 0})");

	/* Every shorter copy ends before the second value: refused, never read past. */
	for (u32 len = 0; len < sizeof(typical) - 2; len++)
		expect(typical, len, -1, -1, "a \\_S5 cut short is refused");

	static const u8 root[] = {0x08, 0x5c, S5, 0x12, 0x06, 0x02, 0x00, 0x01};
	expect(root, sizeof(root), 0, 1, "Name (\\_S5_, Package {Zero, One})");

	static const u8 one[] = {0x08, S5, 0x12, 0x04, 0x01, 0x0a, 0x06};
	expect(one, sizeof(one), 6, 6, "a package with one value gives it for both");

	static const u8 word[] = {0x08, S5,   0x12, 0x09, 0x02, 0x0b, 0x07,
				  0x00, 0x0c, 0x03, 0,	  0,	0};
	expect(word, sizeof(word), 7, 3, "word and dword constants");

	static const u8 longlen[] = {0x08, S5, 0x12, 0x40, 0x01, 0x02, 0x0a, 0x02, 0x0a, 0x04};
	expect(longlen, sizeof(longlen), 2, 4, "a two-byte PkgLength");

	static const u8 big[] = {0x08, S5, 0x12, 0x05, 0x02, 0x0a, 0x08, 0x0a, 0x00};
	expect(big, sizeof(big), -1, -1, "a value over 7 (SLP_TYP is 3 bits) is refused");

	static const u8 bigb[] = {0x08, S5, 0x12, 0x05, 0x02, 0x0a, 0x01, 0x0b, 0x00, 0x01};
	expect(bigb, sizeof(bigb), -1, -1, "a second value over 7 is refused");

	static const u8 empty[] = {0x08, S5, 0x12, 0x02, 0x00};
	expect(empty, sizeof(empty), -1, -1, "an empty package is refused");

	static const u8 method[] = {0x14, S5, 0x12, 0x05, 0x02, 0x0a, 0x05, 0x0a, 0x05};
	expect(method, sizeof(method), -1, -1, "_S5_ not after a NameOp is refused");

	static const u8 string[] = {0x0d, S5, 0x00, 0x08, 'X', '_', 'S', '5', 0x0a, 0x01};
	expect(string, sizeof(string), -1, -1, "_S5_ inside a string is refused");

	static const u8 notpkg[] = {0x08, S5, 0x0a, 0x05};
	expect(notpkg, sizeof(notpkg), -1, -1, "a name that is not a package is refused");

	static const u8 badint[] = {0x08, S5, 0x12, 0x05, 0x02, 0x70, 0x05, 0x0a, 0x05};
	expect(badint, sizeof(badint), -1, -1, "a value that is not a constant is refused");

	/* A bad definition first, then a good one: the good one is used. */
	static const u8 second[] = {0x08, S5,	0x12, 0x02, 0x00, 0x08,
				    S5,	  0x12, 0x03, 0x01, 0x0a, 0x03};
	expect(second, sizeof(second), 3, 3, "a bad \\_S5 is skipped for a later good one");

	static const u8 lead[] = {S5, 0x12, 0x03, 0x01, 0x0a, 0x03};
	expect(lead, sizeof(lead), -1, -1, "_S5_ at the very start has no NameOp");

	/* Devices. */
	struct aml_mmio_device d[4];
	int n = aml_find_mmio_devices(two, sizeof(two), "LNRO0005", d, 4);

	check(n == 2 && d[0].base == 0x0a000000u && d[0].size == 0x200 && d[0].has_irq &&
		  d[0].gsiv == 48 && d[1].base == 0x0a000200u && d[1].gsiv == 49,
	      "two virtio devices: registers and interrupts");
	check(aml_find_mmio_devices(two, sizeof(two), "LNRO0005", d, 1) == 2 &&
		  d[0].base == 0x0a000000u,
	      "more devices than room: counted, only max stored");
	check(aml_find_mmio_devices(two, sizeof(two), "QEMU0002", d, 4) == 0,
	      "another _HID is not found");
	check(aml_find_mmio_devices(two, sizeof(two), "LNRO000", d, 4) == 0,
	      "a _HID that only starts the same is not found");
	for (u32 len = 0; len < sizeof(two) / 2; len++)
		check(aml_find_mmio_devices(two, len, "LNRO0005", d, 4) == 0,
		      "a device cut short is skipped, never read past");
	for (u32 i = 0; i < sizeof(two); i++)
		overrun[i] = two[i];
	overrun[45] = 0x20; /* first Memory32Fixed: descriptor length 0x0009 -> 0x0020 */
	n = aml_find_mmio_devices(overrun, sizeof(overrun), "LNRO0005", d, 4);
	check(n == 1 && d[0].base == 0x0a000200u, "a descriptor past its buffer: device skipped");

	static const u8 noreg[] = {HID_LNRO, 0x08, '_',	 'C',  'R',  'S',  0x11,
				   0x0e,     0x0a, 0x0b, 0x89, 0x06, 0x00, 0x01,
				   0x01,     0x30, 0x00, 0x00, 0x00, 0x79, 0x00};
	check(aml_find_mmio_devices(noreg, sizeof(noreg), "LNRO0005", d, 4) == 0,
	      "a _CRS without registers is skipped");

	/* A _HID without a _CRS, then another device's: the second device's only. */
	static const u8 nocrs[] = {HID_LNRO, VR(2)};
	n = aml_find_mmio_devices(nocrs, sizeof(nocrs), "LNRO0005", d, 4);
	check(n == 1 && d[0].base == 0x0a000400u, "a _CRS is never taken from the next device");

	/*
	 * PCI host bridge windows: QEMU virt's PCI0 with its real _CRS (bus range, 32-bit
	 * memory, I/O, 64-bit memory), after a nested device with a decoy memory _CRS.
	 */
	static const u8 pci0[] = {
	    0x5b, 0x82, 0x44, 0x0c, 0x50, 0x43, 0x49, 0x30, 0x08, 0x5f, 0x48, 0x49, 0x44, 0x0d,
	    0x50, 0x4e, 0x50, 0x30, 0x41, 0x30, 0x38, 0x00, 0x5b, 0x82, 0x30, 0x53, 0x30, 0x30,
	    0x5f, 0x08, 0x5f, 0x41, 0x44, 0x52, 0x00, 0x08, 0x5f, 0x43, 0x52, 0x53, 0x11, 0x1f,
	    0x0a, 0x1c, 0x87, 0x17, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
	    0x00, 0x00, 0xff, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00,
	    0x79, 0x00, 0x08, 0x5f, 0x43, 0x52, 0x53, 0x11, 0x48, 0x07, 0x0a, 0x74, 0x88, 0x0d,
	    0x00, 0x02, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x01,
	    0x87, 0x17, 0x00, 0x00, 0x0c, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
	    0xff, 0xff, 0xfe, 0x3e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x2e, 0x87, 0x17,
	    0x00, 0x01, 0x0c, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
	    0x00, 0x00, 0x00, 0x00, 0xff, 0x3e, 0x00, 0x00, 0x01, 0x00, 0x8a, 0x2b, 0x00, 0x00,
	    0x0c, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	    0x80, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00,
	    0x79, 0x00,
	};
	struct aml_window w[4];

	n = aml_find_pci_windows(pci0, sizeof(pci0), w, 4);
	check(n == 2, "PCI0: two memory windows (bus range and I/O skipped)");
	check(n >= 1 && w[0].base == 0x10000000u && w[0].size == 0x2eff0000u &&
		  w[0].translation == 0,
	      "PCI0: 32-bit window 0x10000000, 0x2eff0000 bytes (DWord descriptor)");
	check(n >= 2 && w[1].base == 0x8000000000ull && w[1].size == 0x8000000000ull,
	      "PCI0: 64-bit window 0x8000000000 (QWord descriptor)");
	check(n < 1 || w[0].base != 0x1000u, "PCI0: a nested device's _CRS is not taken");
	check(aml_find_pci_windows(pci0, sizeof(pci0), w, 1) == 2,
	      "PCI0: every window counted even past max");

	/* Cut anywhere: the device or its _CRS no longer fits, so nothing is taken. */
	for (u32 cut = 0; cut < sizeof(pci0); cut++)
		check(aml_find_pci_windows(pci0, cut, w, 4) == 0, "PCI0 cut short: nothing taken");

	/* The same bytes with another _HID: not a host bridge. */
	static u8 other[sizeof(pci0)];

	for (u32 i = 0; i < sizeof(pci0); i++)
		other[i] = pci0[i];
	other[19] = '9'; /* "PNP0A08" -> "PNP0A98" */
	check(aml_find_pci_windows(other, sizeof(other), w, 4) == 0,
	      "a device with another _HID gives no windows");

	if (failures == 0)
		printf("aml_test: all passed\n");
	return failures != 0;
}
