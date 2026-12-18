/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for lib/sha3.c. Without arguments: known answers (the empty message, "abc"
 * and FIPS 202's 1600-bit example), and the incremental interface giving the same output
 * as the one-call forms. With "gen": prints the outputs for messages of every length
 * from 0 to 400 bytes, which tests/crypto_test.sh compares with an independent
 * implementation (Python's hashlib).
 */

#include "lib/sha3.h"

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

static bool hex_equal(const u8 *got, usize n, const char *hex)
{
	for (usize i = 0; i < n; i++) {
		u32 v = 0;

		for (int k = 0; k < 2; k++) {
			char ch = hex[2 * i + k];

			if (ch == '\0')
				return false;
			v = v * 16 + (u32)(ch <= '9' ? ch - '0' : ch - 'a' + 10);
		}
		if (got[i] != v)
			return false;
	}
	return hex[2 * n] == '\0';
}

static bool bytes_equal(const u8 *a, const u8 *b, usize n)
{
	for (usize i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static void test_known_answers(void)
{
	u8 out[64];
	static u8 a3[200];

	sha3_256(out, "", 0);
	check(
	    hex_equal(out, 32, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a"),
	    "FAIL SHA3-256 of the empty message");
	sha3_256(out, "abc", 3);
	check(
	    hex_equal(out, 32, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532"),
	    "FAIL SHA3-256 of \"abc\"");
	sha3_512(out, "abc", 3);
	check(hex_equal(out, 64,
			"b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e"
			"10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0"),
	      "FAIL SHA3-512 of \"abc\"");
	for (usize i = 0; i < sizeof(a3); i++)
		a3[i] = 0xa3;
	sha3_256(out, a3, sizeof(a3));
	check(
	    hex_equal(out, 32, "79f38adec5c20307a98ef76e8324afbfd46cfd81b22e3973c65fa1bd9de31787"),
	    "FAIL SHA3-256 of 200 bytes of 0xa3");
	shake128(out, 32, "", 0);
	check(
	    hex_equal(out, 32, "7f9c2ba4e88f827d616045507605853ed73b8093f6efbc88eb1a6eacfa66ef26"),
	    "FAIL SHAKE128 of the empty message");
	shake256(out, 64, "", 0);
	check(hex_equal(out, 64,
			"46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f"
			"d75dc4ddd8c0f200cb05019d67b592f6fc821c49479ab48640292eacb3b7c4be"),
	      "FAIL SHAKE256 of the empty message");
}

/* Absorbing byte by byte and squeezing in odd-sized pieces must give the same bytes. */
static void test_incremental(void)
{
	static u8 msg[500], whole[600], parts[600];
	struct sha3_ctx c;

	for (usize i = 0; i < sizeof(msg); i++)
		msg[i] = (u8)(i * 13 + 5);
	shake256(whole, sizeof(whole), msg, sizeof(msg));
	shake256_init(&c);
	for (usize i = 0; i < sizeof(msg); i++)
		sha3_absorb(&c, &msg[i], 1);
	for (usize done = 0, step = 1; done < sizeof(parts); done += step, step += 7) {
		if (step > sizeof(parts) - done)
			step = sizeof(parts) - done;
		sha3_squeeze(&c, parts + done, step);
	}
	check(bytes_equal(whole, parts, sizeof(whole)), "FAIL SHAKE256 incremental != one call");

	/* Absorbing after squeezing is refused: the output must not change. */
	u8 again[32], first[32];

	shake128_init(&c);
	sha3_absorb(&c, msg, 10);
	sha3_squeeze(&c, first, 16);
	sha3_absorb(&c, msg, 10);
	sha3_squeeze(&c, first + 16, 16);
	shake128(again, 32, msg, 10);
	check(bytes_equal(first, again, 32), "FAIL absorbing after a squeeze changed the output");

	sha3_wipe(&c);
	bool zero = true;

	for (int i = 0; i < 25; i++)
		zero = zero && c.lanes[i] == 0;
	check(zero, "FAIL sha3_wipe left state behind");
}

static void print_hex(const char *name, usize len, const u8 *out, usize n)
{
	printf("%s %lu ", name, (unsigned long)len);
	for (usize i = 0; i < n; i++)
		printf("%02x", out[i]);
	printf("\n");
}

/* Message of length len: byte i is (i * 7 + len) mod 256, as tests/crypto_test.sh makes. */
static void gen(void)
{
	static u8 msg[400], out[300];

	for (usize len = 0; len <= sizeof(msg); len++) {
		for (usize i = 0; i < len; i++)
			msg[i] = (u8)(i * 7 + len);
		sha3_256(out, msg, len);
		print_hex("sha3_256", len, out, 32);
		sha3_512(out, msg, len);
		print_hex("sha3_512", len, out, 64);
		shake128(out, 200, msg, len);
		print_hex("shake128", len, out, 200);
		shake256(out, 300, msg, len);
		print_hex("shake256", len, out, 300);
	}
}

int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == 'g') {
		gen();
		return 0;
	}
	test_known_answers();
	test_incremental();
	if (failures) {
		printf("crypto_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("crypto_test: known answers passed");
	return 0;
}
