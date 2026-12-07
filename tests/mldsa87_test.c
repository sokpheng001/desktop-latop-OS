/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for ML-DSA-87 (lib/mldsa87.c) against NIST's ACVP test vectors
 * (tests/vectors/mldsa87.txt, given as the argument): key generation must give exactly
 * NIST's public and private keys for each seed. Also checks that the private key's
 * secret parts stay within their ranges and that different seeds give different keys.
 */

#include "lib/mldsa.h"
#include "lib/mldsa87.h"

int puts(const char *s);
int printf(const char *fmt, ...);
void *malloc(unsigned long n);
int open(const char *path, int flags, ...);
long read(int fd, void *buf, unsigned long n);
int close(int fd);

#define HOST_O_RDONLY 0
#define VECTORS_MAX   (1024 * 1024)
#define KEYGEN_CASES  10

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("mldsa87_test: FAILED: %s\n", what);
		failures++;
	}
}

static bool bytes_equal(const u8 *a, const u8 *b, long n)
{
	for (long i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

/* Hex field number n (from 0) of line into out; returns its length in bytes, or -1. */
static long field(const char *line, int n, u8 *out, long max)
{
	while (n-- > 0) {
		while (*line && *line != ' ' && *line != '\n')
			line++;
		if (*line != ' ')
			return -1;
		line++;
	}
	long len = 0;

	for (; line[0] && line[0] != ' ' && line[0] != '\n'; line += 2) {
		u32 v = 0;

		for (int k = 0; k < 2; k++) {
			char ch = line[k];

			if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')) || len >= max)
				return -1;
			v = v * 16 + (u32)(ch <= '9' ? ch - '0' : ch - 'a' + 10);
		}
		out[len++] = (u8)v;
	}
	return len;
}

static bool line_is(const char *line, const char *word)
{
	while (*word)
		if (*line++ != *word++)
			return false;
	return *line == ' ';
}

static int keygen_cases;

/* The private key's s1 and s2 (3 bits per coefficient, stored as eta - w) must lie in
 * [-eta, eta], so every stored value is at most 2 eta = 4 (FIPS 204, 7.2). */
static bool secrets_in_range(const u8 sk[MLDSA87_SK_BYTES])
{
	struct mldsa_poly w;

	for (int i = 0; i < 7 + 8; i++) {
		mldsa_simple_bit_unpack(&w, sk + 128 + i * 96, 3);
		for (int j = 0; j < MLDSA_N; j++)
			if (w.c[j] > 4)
				return false;
	}
	return true;
}

static void run_vector(const char *line)
{
	static u8 seed[64], want_pk[MLDSA87_SK_BYTES], want_sk[MLDSA87_SK_BYTES],
	    pk[MLDSA87_PK_BYTES], sk[MLDSA87_SK_BYTES];
	const long MAX = MLDSA87_SK_BYTES;

	if (line_is(line, "keygen")) {
		bool ok = field(line, 2, seed, 64) == MLDSA87_SEED_BYTES &&
			  field(line, 3, want_pk, MAX) == MLDSA87_PK_BYTES &&
			  field(line, 4, want_sk, MAX) == MLDSA87_SK_BYTES;

		mldsa87_keygen(pk, sk, seed);
		check(ok && bytes_equal(pk, want_pk, MLDSA87_PK_BYTES),
		      "NIST keygen vector: wrong public key");
		check(ok && bytes_equal(sk, want_sk, MLDSA87_SK_BYTES),
		      "NIST keygen vector: wrong private key");
		check(secrets_in_range(sk), "a private key's s1 or s2 is out of range");
		keygen_cases++;
	} else {
		check(false, "unknown line in the vector file");
	}
}

static void test_vectors(const char *path)
{
	char *buf = malloc(VECTORS_MAX + 1);
	int fd = open(path, HOST_O_RDONLY);
	long n, size = 0;

	if (!buf || fd < 0) {
		check(false, "cannot read the vector file");
		return;
	}
	while (size < VECTORS_MAX && (n = read(fd, buf + size, VECTORS_MAX - size)) > 0)
		size += n;
	close(fd);
	buf[size] = '\0';
	for (char *line = buf; *line;) {
		char *end = line;

		while (*end && *end != '\n')
			end++;
		if (*line != '#' && end > line)
			run_vector(line);
		line = *end ? end + 1 : end;
	}
	check(keygen_cases == KEYGEN_CASES, "the vector file does not hold the expected cases");
}

/* Seeds differing in one bit give unrelated keys. */
static void test_seeds(void)
{
	static u8 pk1[MLDSA87_PK_BYTES], sk1[MLDSA87_SK_BYTES], pk2[MLDSA87_PK_BYTES],
	    sk2[MLDSA87_SK_BYTES];
	u8 xi[32] = {0};

	mldsa87_keygen(pk1, sk1, xi);
	xi[31] ^= 0x80;
	mldsa87_keygen(pk2, sk2, xi);
	check(!bytes_equal(pk1, pk2, 32) && !bytes_equal(sk1 + 32, sk2 + 32, 32),
	      "a changed seed gave the same key");
	check(secrets_in_range(sk1) && secrets_in_range(sk2),
	      "a private key's s1 or s2 is out of range");
}

int main(int argc, char **argv)
{
	test_seeds();
	if (argc > 1)
		test_vectors(argv[1]);
	else
		check(false, "no vector file given");
	if (failures) {
		printf("mldsa87_test: %d failure(s)\n", failures);
		return 1;
	}
	printf("mldsa87_test: all passed, with %d NIST ML-DSA-87 key generation vectors\n",
	       keygen_cases);
	return 0;
}
