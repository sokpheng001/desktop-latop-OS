/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * SLH-DSA-SHAKE-256s (lib/slhdsa.c) against NIST's ACVP test vectors for FIPS 205
 * (tests/vectors/slhdsa256s.txt): key generation, deterministic and hedged signing (pure
 * and internal) must give NIST's keys and signatures byte for byte; every NIST signature
 * must verify as NIST says, including modified ones and wrong lengths. Also: our own
 * signatures verify, a context over 255 bytes is refused, and a signature made with one
 * context does not verify with another.
 */

#include "lib/slhdsa.h"

int puts(const char *s);
int printf(const char *fmt, ...);
void *malloc(unsigned long n);
int open(const char *path, int flags, ...);
long read(int fd, void *buf, unsigned long n);
int close(int fd);

#define HOST_O_RDONLY 0
#define VECTORS_MAX   (2 * 1024 * 1024)
#define KEYGEN_CASES  10
#define SIGN_CASES    4
#define VERIFY_CASES  16
#define MSG_MAX	      8192
#define SIG_MAX	      (SLHDSA_SIG_BYTES + 16)

static int failures;
static int keygen_cases, sign_cases, verify_cases;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("slhdsa256s_test: FAILED: %s\n", what);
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

/* Hex field number n (from 0) of line into out ("-" is empty); its length, or -1. */
static long field(const char *line, int n, u8 *out, long max)
{
	while (n-- > 0) {
		while (*line && *line != ' ' && *line != '\n')
			line++;
		if (*line != ' ')
			return -1;
		line++;
	}
	if (line[0] == '-' && (line[1] == ' ' || line[1] == '\n' || line[1] == '\0'))
		return 0;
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

static u8 msg[MSG_MAX], ctx[256], sig[SLHDSA_SIG_BYTES], want[SIG_MAX];

static void run_keygen(const char *line)
{
	u8 sk_seed[SLHDSA_N], sk_prf[SLHDSA_N], pk_seed[SLHDSA_N];
	u8 want_sk[SLHDSA_SK_BYTES], want_pk[SLHDSA_PK_BYTES], sk[SLHDSA_SK_BYTES],
	    pk[SLHDSA_PK_BYTES];
	bool ok = field(line, 2, sk_seed, SLHDSA_N) == SLHDSA_N &&
		  field(line, 3, sk_prf, SLHDSA_N) == SLHDSA_N &&
		  field(line, 4, pk_seed, SLHDSA_N) == SLHDSA_N &&
		  field(line, 5, want_sk, SLHDSA_SK_BYTES) == SLHDSA_SK_BYTES &&
		  field(line, 6, want_pk, SLHDSA_PK_BYTES) == SLHDSA_PK_BYTES;

	slhdsa_keygen_internal(pk, sk, sk_seed, sk_prf, pk_seed);
	check(ok && bytes_equal(sk, want_sk, SLHDSA_SK_BYTES),
	      "NIST keygen vector: wrong private key");
	check(ok && bytes_equal(pk, want_pk, SLHDSA_PK_BYTES),
	      "NIST keygen vector: wrong public key");
	keygen_cases++;
}

static void run_sign(const char *line, bool external)
{
	u8 sk[SLHDSA_SK_BYTES], rnd[SLHDSA_N];
	long rnd_len = field(line, 3, rnd, SLHDSA_N);
	long msg_len = field(line, 4, msg, MSG_MAX);
	long ctx_len = external ? field(line, 5, ctx, sizeof(ctx)) : 0;
	bool ok = field(line, 2, sk, SLHDSA_SK_BYTES) == SLHDSA_SK_BYTES &&
		  (rnd_len == 0 || rnd_len == SLHDSA_N) && msg_len >= 0 && ctx_len >= 0 &&
		  field(line, external ? 6 : 5, want, SIG_MAX) == SLHDSA_SIG_BYTES;
	const u8 *addrnd = rnd_len ? rnd : NULL;

	if (!ok) {
		check(false, "a sign vector could not be read");
		return;
	}
	if (external)
		check(slhdsa_sign(sig, msg, (usize)msg_len, ctx, (usize)ctx_len, sk, addrnd) == 0,
		      "signing refused a NIST context");
	else
		slhdsa_sign_internal(sig, msg, (usize)msg_len, sk, addrnd);
	check(bytes_equal(sig, want, SLHDSA_SIG_BYTES), "NIST sign vector: wrong signature");

	/* Our own signature verifies, and not with a changed context or message. */
	const u8 *pk = sk + 2 * SLHDSA_N;

	if (external) {
		check(slhdsa_verify(msg, (usize)msg_len, sig, SLHDSA_SIG_BYTES, ctx, (usize)ctx_len,
				    pk),
		      "our signature did not verify");
		check(!slhdsa_verify(msg, (usize)msg_len, sig, SLHDSA_SIG_BYTES, ctx,
				     (usize)ctx_len + (ctx_len < 255 ? 1 : -1), pk),
		      "a signature verified with another context");
		check(slhdsa_sign(sig, msg, (usize)msg_len, ctx, 256, sk, addrnd) == -1,
		      "a 256-byte context was accepted for signing");
		check(!slhdsa_verify(msg, (usize)msg_len, want, SLHDSA_SIG_BYTES, ctx, 256, pk),
		      "a 256-byte context was accepted for verifying");
	} else {
		check(slhdsa_verify_internal(msg, (usize)msg_len, sig, SLHDSA_SIG_BYTES, pk),
		      "our internal signature did not verify");
		msg[0] ^= 1;
		check(!slhdsa_verify_internal(msg, (usize)msg_len, sig, SLHDSA_SIG_BYTES, pk),
		      "a signature verified for another message");
	}
	sign_cases++;
}

/* The PASS field (number 2) of a verify line: whether NIST says it verifies. */
static bool expected_pass(const char *line)
{
	for (int n = 0; n < 2; n++) {
		while (*line && *line != ' ')
			line++;
		if (*line)
			line++;
	}
	return line[0] == '1';
}

static void run_verify(const char *line, bool external)
{
	u8 pk[SLHDSA_PK_BYTES];
	long msg_len = field(line, 4, msg, MSG_MAX);
	long ctx_len = external ? field(line, 5, ctx, sizeof(ctx)) : 0;
	long sig_len = field(line, external ? 6 : 5, want, SIG_MAX);
	bool ok = field(line, 3, pk, SLHDSA_PK_BYTES) == SLHDSA_PK_BYTES && msg_len >= 0 &&
		  ctx_len >= 0 && sig_len > 0;

	if (!ok) {
		check(false, "a verify vector could not be read");
		return;
	}
	bool got = external ? slhdsa_verify(msg, (usize)msg_len, want, (usize)sig_len, ctx,
					    (usize)ctx_len, pk)
			    : slhdsa_verify_internal(msg, (usize)msg_len, want, (usize)sig_len, pk);

	check(got == expected_pass(line), "NIST verify vector: wrong result");
	verify_cases++;
}

int main(int argc, char **argv)
{
	char *text = malloc(VECTORS_MAX + 1);
	long len = 0, n;
	int fd = argc > 1 ? open(argv[1], HOST_O_RDONLY) : -1;

	if (!text || fd < 0) {
		puts("slhdsa256s_test: cannot read the test vectors");
		return 1;
	}
	while (len < VECTORS_MAX && (n = read(fd, text + len, VECTORS_MAX - len)) > 0)
		len += n;
	close(fd);
	text[len] = '\0';

	for (char *line = text; *line;) {
		char *end = line;

		while (*end && *end != '\n')
			end++;
		if (line_is(line, "keygen"))
			run_keygen(line);
		else if (line_is(line, "sign") || line_is(line, "signi"))
			run_sign(line, line[4] == ' ');
		else if (line_is(line, "verify") || line_is(line, "verifyi"))
			run_verify(line, line[6] == ' ');
		line = *end ? end + 1 : end;
	}
	check(keygen_cases == KEYGEN_CASES && sign_cases == SIGN_CASES &&
		  verify_cases == VERIFY_CASES,
	      "not every test vector was run");
	if (failures) {
		puts("slhdsa256s_test: FAILED");
		return 1;
	}
	printf("slhdsa256s_test: %d keygen, %d sign and %d verify vectors from NIST pass\n",
	       keygen_cases, sign_cases, verify_cases);
	return 0;
}
