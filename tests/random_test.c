/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the kernel's random number generator (kernel/random.c). Without
 * arguments: key requests are refused (and the buffer zeroed) until 256 bits are
 * credited, credit is capped at 8 bits per byte, outputs never repeat, an input with no
 * credit still changes the output, and the key is replaced after each request. With
 * "gen": prints the outputs for fixed inputs, which tests/random_test.sh recomputes
 * from the construction in kernel/random.c with Python's hashlib.
 */

#include "random.h"

int puts(const char *s);
int printf(const char *fmt, ...);

/* The generator masks interrupts around its state; the host has none. */
unsigned long arch_irq_save(void)
{
	return 0;
}

void arch_irq_restore(unsigned long flags)
{
	(void)flags;
}

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("random_test: FAILED: %s\n", what);
		failures++;
	}
}

static bool same(const u8 *a, const u8 *b, usize n)
{
	for (usize i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static bool all(const u8 *a, usize n, u8 v)
{
	for (usize i = 0; i < n; i++)
		if (a[i] != v)
			return false;
	return true;
}

static void print_hex(const char *name, const u8 *p, usize n)
{
	printf("%s ", name);
	for (usize i = 0; i < n; i++)
		printf("%02x", p[i]);
	printf("\n");
}

/* Fixed inputs for the comparison with hashlib (see random_test.sh). */
static void gen(void)
{
	u8 in[40], out[100];

	for (int i = 0; i < 40; i++)
		in[i] = (u8)(i * 3 + 1);
	random_bytes(out, 16);
	print_hex("out0", out, 16);
	random_add(in, 40, 0);
	random_bytes(out, 100);
	print_hex("out1", out, 100);
	random_add(in, 7, 0);
	random_bytes(out, 0);
	random_bytes(out, 33);
	print_hex("out3", out, 33);
}

static void test_properties(void)
{
	u8 a[64], b[64], seed[32];

	for (int i = 0; i < 32; i++)
		seed[i] = (u8)(0xa5 ^ i);

	/* Weak: output works, keys are refused and the buffer is zeroed. */
	check(!random_strong() && random_credited() == 0, "a new generator is not weak");
	for (int i = 0; i < 64; i++)
		a[i] = 0xee;
	check(random_key_bytes(a, 64) == -1 && all(a, 64, 0),
	      "a key was given (or the buffer kept) before any credit");

	/* Credit is capped at 8 bits a byte: 4 bytes claiming 1000 bits count as 32. */
	random_add(seed, 4, 1000);
	check(random_credited() == 32, "credit is not capped at 8 bits per byte");
	random_add(seed, 27, 216);
	check(random_credited() == 248 && !random_strong(), "248 bits counted as strong");
	check(random_key_bytes(a, 64) == -1, "a key was given at 248 bits");
	random_add(seed, 1, 8);
	check(random_strong(), "256 bits not counted as strong");
	check(random_key_bytes(a, 64) == 0 && !all(a, 64, 0), "no key at 256 bits");

	/* Outputs differ from one request to the next. */
	random_bytes(b, 64);
	check(!same(a, b, 64), "two requests gave the same output");

	/* Uncredited input still changes the stream; credit does not change. */
	u32 before = random_credited();

	random_bytes(a, 64);
	random_add("x", 1, 0);
	random_bytes(b, 64);
	check(!same(a, b, 64) && random_credited() == before,
	      "uncredited input changed the credit or not the output");

	/* Oversized requests: keys refused, plain output limited to RANDOM_MAX_REQUEST. */
	static u8 big[RANDOM_MAX_REQUEST + 1];

	big[0] = 0xee;
	check(random_key_bytes(big, sizeof(big)) == -1 && all(big, sizeof(big), 0),
	      "a key request over the limit was not refused");
}

int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == 'g') {
		gen();
		return 0;
	}
	test_properties();
	if (failures) {
		printf("random_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("random_test: all passed");
	return 0;
}
