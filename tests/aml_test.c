/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the \_S5 search in ACPI Machine Language (lib/aml.c): the values are
 * found in the usual encodings, and AML that is cut short, not a Name definition, or
 * holds values outside SLP_TYP is refused.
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

	if (failures == 0)
		printf("aml_test: all passed\n");
	return failures != 0;
}
