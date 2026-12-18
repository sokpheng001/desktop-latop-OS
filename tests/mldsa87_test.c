/*
 * Project: Wyrm OS
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for ML-DSA-87 (lib/mldsa87.c) against NIST's ACVP test vectors
 * (tests/vectors/mldsa87.txt, given as the argument): key generation must give exactly
 * NIST's public and private keys for each seed, signing (deterministic, hedged, and
 * Sign_internal) exactly NIST's signatures, and verification NIST's verdict on valid and
 * modified signatures and messages. Also checks that the private key's secret
 * parts stay within their ranges, that different seeds give different keys, that a
 * signature's z and hints are well formed, that different random values give different
 * signatures, and that a context string over 255 bytes is refused. Signatures made here
 * must verify, and fail after any change: to the message, the context, any part of the
 * signature (c~, z, hints), a malformed hint encoding or a z out of range.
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
#define SIGN_CASES    10
#define VERIFY_CASES  13
#define MSG_MAX	      16384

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

static int keygen_cases, sign_cases, verify_cases;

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
	} else if (line_is(line, "sign") || line_is(line, "signi")) {
		static u8 msg[MSG_MAX], ctx[256], rnd[64], want[MLDSA87_SIG_BYTES + 1],
		    sig[MLDSA87_SIG_BYTES];
		bool external = line[4] == ' ';
		long msg_len = field(line, 4, msg, MSG_MAX);
		long ctx_len = external ? field(line, 5, ctx, sizeof(ctx)) : 0;
		bool ok = field(line, 2, sk, MAX) == MLDSA87_SK_BYTES &&
			  field(line, 3, rnd, 64) == MLDSA87_RND_BYTES && msg_len >= 0 &&
			  ctx_len >= 0 &&
			  field(line, external ? 6 : 5, want, sizeof(want)) == MLDSA87_SIG_BYTES;
		int rc = external
			     ? mldsa87_sign(sig, sk, msg, (usize)msg_len, ctx, (usize)ctx_len, rnd)
			     : mldsa87_sign_internal(sig, sk, msg, (usize)msg_len, rnd);

		check(ok && rc == 0 && bytes_equal(sig, want, MLDSA87_SIG_BYTES),
		      external ? "NIST signing vector: wrong signature"
			       : "NIST internal signing vector: wrong signature");
		sign_cases++;
	} else if (line_is(line, "verify") || line_is(line, "verifyi")) {
		static u8 msg[MSG_MAX], ctx[256], sig[MLDSA87_SIG_BYTES + 1];
		bool external = line[6] == ' ';
		const char *p = line + (external ? 7 : 8);

		while (*p && *p != ' ')
			p++; /* the case number */
		bool pass = p[0] == ' ' && p[1] == '1' && p[2] == ' ';
		long msg_len = field(line, 4, msg, MSG_MAX);
		long ctx_len = external ? field(line, 5, ctx, sizeof(ctx)) : 0;
		bool ok = p[0] == ' ' && (p[1] == '0' || p[1] == '1') && p[2] == ' ' &&
			  field(line, 3, pk, MLDSA87_PK_BYTES) == MLDSA87_PK_BYTES &&
			  msg_len >= 0 && ctx_len >= 0 &&
			  field(line, external ? 6 : 5, sig, sizeof(sig)) == MLDSA87_SIG_BYTES;
		bool valid = external
				 ? mldsa87_verify(pk, msg, (usize)msg_len, ctx, (usize)ctx_len, sig)
				 : mldsa87_verify_internal(pk, msg, (usize)msg_len, sig);

		check(ok && valid == pass,
		      external ? "NIST verification vector: wrong verdict"
			       : "NIST internal verification vector: wrong verdict");
		verify_cases++;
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
	check(keygen_cases == KEYGEN_CASES && sign_cases == SIGN_CASES &&
		  verify_cases == VERIFY_CASES,
	      "the vector file does not hold the expected cases");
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

/* Signatures made here: z within gamma1 - beta, the hints a valid HintBitPack encoding
 * with at most omega ones; another random value gives another signature, the same one
 * the same signature; a context string over 255 bytes is refused. */
static void test_signing(void)
{
	static u8 pk[MLDSA87_PK_BYTES], sk[MLDSA87_SK_BYTES], sig1[MLDSA87_SIG_BYTES],
	    sig2[MLDSA87_SIG_BYTES], ctx[256];
	static struct mldsa_poly h[8];
	u8 xi[32] = {1}, rnd[32] = {2}, msg[3] = {'a', 'b', 'c'};
	struct mldsa_poly z;

	mldsa87_keygen(pk, sk, xi);
	for (int round = 0; round < 8; round++) {
		rnd[0] = (u8)round;
		check(mldsa87_sign(sig1, sk, msg, 3, ctx, 13, rnd) == 0, "signing failed");
		for (int s = 0; s < 7; s++) {
			mldsa_bit_unpack(&z, sig1 + 64 + s * 640, 1u << 19, 20);
			for (int i = 0; i < MLDSA_N; i++) {
				u32 x = z.c[i], mag = x <= (MLDSA_Q - 1) / 2 ? x : MLDSA_Q - x;

				if (mag >= (1u << 19) - 120) {
					check(false, "a signature's z is out of range");
					s = 7;
					break;
				}
			}
		}
		check(mldsa_hint_unpack(h, sig1 + 64 + 7 * 640, 8, 75) == 0,
		      "a signature's hints are malformed");
		check(mldsa87_sign(sig2, sk, msg, 3, ctx, 13, rnd) == 0 &&
			  bytes_equal(sig1, sig2, MLDSA87_SIG_BYTES),
		      "the same random value gave another signature");
		rnd[1] ^= 1;
		check(mldsa87_sign(sig2, sk, msg, 3, ctx, 13, rnd) == 0 &&
			  !bytes_equal(sig1, sig2, 64),
		      "another random value gave the same signature");
		rnd[1] ^= 1;
	}
	check(mldsa87_sign(sig1, sk, msg, 3, ctx, 255, rnd) == 0, "a 255-byte context was refused");
	check(mldsa87_verify(pk, msg, 3, ctx, 255, sig1), "a 255-byte context does not verify");
	check(mldsa87_sign(sig1, sk, msg, 3, ctx, 256, rnd) == -1,
	      "a 256-byte context was accepted");
	check(!mldsa87_verify(pk, msg, 3, ctx, 256, sig1),
	      "verification accepted a 256-byte context");
}

/* A signature made here verifies; any change makes it invalid. */
static void test_verification(void)
{
	static u8 pk[MLDSA87_PK_BYTES], sk[MLDSA87_SK_BYTES], sig[MLDSA87_SIG_BYTES],
	    bad[MLDSA87_SIG_BYTES], pk2[MLDSA87_PK_BYTES], sk2[MLDSA87_SK_BYTES];
	u8 xi[32] = {3}, rnd[32] = {4}, msg[5] = {'h', 'e', 'l', 'l', 'o'},
	   ctx[3] = {'o', 's', '1'};
	const int H = 64 + 7 * 640; /* the hint encoding */

	mldsa87_keygen(pk, sk, xi);
	check(mldsa87_sign(sig, sk, msg, 5, ctx, 3, rnd) == 0, "signing failed");
	check(mldsa87_verify(pk, msg, 5, ctx, 3, sig), "a valid signature does not verify");
	check(!mldsa87_verify(pk, msg, 4, ctx, 3, sig), "a shortened message verifies");
	msg[0] ^= 1;
	check(!mldsa87_verify(pk, msg, 5, ctx, 3, sig), "a changed message verifies");
	msg[0] ^= 1;
	check(!mldsa87_verify(pk, msg, 5, ctx, 2, sig), "another context verifies");
	check(!mldsa87_verify(pk, msg, 5, NULL, 0, sig), "an empty context verifies");
	check(!mldsa87_verify_internal(pk, msg, 5, sig),
	      "the internal form verifies an external signature");
	xi[0] = 5;
	mldsa87_keygen(pk2, sk2, xi);
	check(!mldsa87_verify(pk2, msg, 5, ctx, 3, sig), "another key verifies the signature");

	/* one bit flipped anywhere in c~, z or the hint positions and counts */
	for (int pos = 0; pos < MLDSA87_SIG_BYTES; pos += 37) {
		for (int i = 0; i < MLDSA87_SIG_BYTES; i++)
			bad[i] = sig[i];
		bad[pos] ^= (u8)(1u << (pos % 8));
		check(!mldsa87_verify(pk, msg, 5, ctx, 3, bad), "a changed signature verifies");
	}
	/* a z coefficient at gamma1 - beta (packed as gamma1 - z) */
	struct mldsa_poly z;

	for (int i = 0; i < MLDSA87_SIG_BYTES; i++)
		bad[i] = sig[i];
	mldsa_bit_unpack(&z, bad + 64, 1u << 19, 20);
	z.c[0] = (1u << 19) - 120;
	mldsa_bit_pack(bad + 64, &z, 1u << 19, 20);
	check(!mldsa87_verify(pk, msg, 5, ctx, 3, bad), "a z at gamma1 - beta verifies");
	/* malformed hints: non-zero padding after the last position */
	for (int i = 0; i < MLDSA87_SIG_BYTES; i++)
		bad[i] = sig[i];
	check(bad[H + 75 + 7] < 75, "the test signature uses every hint position");
	bad[H + 74] = 1;
	check(!mldsa87_verify(pk, msg, 5, ctx, 3, bad), "non-zero hint padding verifies");
	/* malformed hints: a count past omega */
	for (int i = 0; i < MLDSA87_SIG_BYTES; i++)
		bad[i] = sig[i];
	bad[H + 75 + 7] = 76;
	check(!mldsa87_verify(pk, msg, 5, ctx, 3, bad), "a hint count past omega verifies");

	/* A 256-byte context would wrap the length byte to 0: the signature of (no context,
	 * context || message) must not verify as (256-byte context, message). */
	static u8 long_ctx[256], joined[256 + 5];

	for (int i = 0; i < 256; i++)
		joined[i] = long_ctx[i] = (u8)i;
	for (int i = 0; i < 5; i++)
		joined[256 + i] = msg[i];
	check(mldsa87_sign(sig, sk, joined, sizeof(joined), NULL, 0, rnd) == 0 &&
		  mldsa87_verify(pk, joined, sizeof(joined), NULL, 0, sig),
	      "signing a long message failed");
	check(!mldsa87_verify(pk, msg, 5, long_ctx, 256, sig),
	      "a 256-byte context wrapped around to another message");
}

/* Many signatures made here must all verify. A signing try with more than omega hints
 * must be rejected, or its packed hints would be cut short and the signature would not
 * verify; this is how the omega check is exercised. */
#define MANY_SIGNATURES 300

static void test_many(void)
{
	static u8 pk[MLDSA87_PK_BYTES], sk[MLDSA87_SK_BYTES], sig[MLDSA87_SIG_BYTES];
	u8 xi[32] = {7}, rnd[32] = {0}, msg[8];
	int bad = 0;

	mldsa87_keygen(pk, sk, xi);
	for (int n = 0; n < MANY_SIGNATURES; n++) {
		for (int i = 0; i < 8; i++)
			msg[i] = (u8)(n >> (i % 2 * 8));
		msg[7] = (u8)n;
		rnd[0] = (u8)n;
		rnd[1] = (u8)(n >> 8);
		if (mldsa87_sign(sig, sk, msg, 8, NULL, 0, rnd) != 0 ||
		    !mldsa87_verify(pk, msg, 8, NULL, 0, sig))
			bad++;
	}
	check(bad == 0, "a signature made here does not verify");
}

int main(int argc, char **argv)
{
	test_seeds();
	test_signing();
	test_verification();
	test_many();
	if (argc > 1)
		test_vectors(argv[1]);
	else
		check(false, "no vector file given");
	if (failures) {
		printf("mldsa87_test: %d failure(s)\n", failures);
		return 1;
	}
	printf("mldsa87_test: all passed, with %d NIST ML-DSA-87 key generation, %d signing "
	       "and %d verification vectors\n",
	       keygen_cases, sign_cases, verify_cases);
	return 0;
}
