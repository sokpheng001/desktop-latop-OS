/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the ML-KEM building blocks (lib/mlkem.c). Without arguments: the
 * reduction for every input below 2^24, Compress and Decompress for every input and
 * every d against exact rational arithmetic (and the error bound of FIPS 203, 4.2.1),
 * sampled coefficients below q, the NTT's inverse, multiplication in NTT form
 * against schoolbook multiplication mod X^256 + 1, and the byte encoding. With "gen":
 * prints sampling and NTT outputs for fixed inputs, which tests/mlkem_test.sh compares
 * with a separate Python implementation of the same FIPS 203 algorithms. With a file of
 * NIST test vectors (tests/vectors/mlkem1024.txt): ML-KEM-1024 key generation,
 * encapsulation, decapsulation (valid and modified ciphertexts) and the key checks must
 * give exactly NIST's results; and a key pair made here must agree on the secret.
 */

#include "lib/mlkem.h"
#include "lib/mlkem1024.h"

int puts(const char *s);
int printf(const char *fmt, ...);
void *malloc(unsigned long n);
int open(const char *path, int flags, ...);
long read(int fd, void *buf, unsigned long n);
int close(int fd);

#define HOST_O_RDONLY 0
#define VECTORS_MAX   (1024 * 1024)

#define Q MLKEM_Q

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("mlkem_test: FAILED: %s\n", what);
		failures++;
	}
}

static u32 lcg_state = 12345;

static u32 next(void)
{
	lcg_state = lcg_state * 1103515245u + 12345u;
	return lcg_state >> 8;
}

static void random_poly(struct mlkem_poly *f)
{
	for (int i = 0; i < MLKEM_N; i++)
		f->c[i] = (u16)(next() % Q);
}

static bool poly_equal(const struct mlkem_poly *a, const struct mlkem_poly *b)
{
	for (int i = 0; i < MLKEM_N; i++)
		if (a->c[i] != b->c[i])
			return false;
	return true;
}

static bool bytes_equal(const u8 *a, const u8 *b, usize n)
{
	for (usize i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static void test_reduce(void)
{
	bool ok = true;

	for (u32 x = 0; x < (1u << 24); x++)
		ok &= mlkem_reduce(x) == x % Q;
	check(ok, "mlkem_reduce differs from x mod q below 2^24");
}

static void test_compress(void)
{
	bool ok = true, bound = true, back = true;

	for (u32 d = 1; d <= 11; d++) {
		u32 two_d = 1u << d;

		for (u32 x = 0; x < Q; x++) {
			/* round(2^d x / q) = floor((2^(d+1) x + q) / 2q), then mod 2^d. */
			u32 want = ((2 * two_d * x + Q) / (2 * Q)) % two_d;
			u16 y = mlkem_compress((u16)x, d);

			ok &= y == want;
			/* |Decompress(Compress(x)) - x| mod+- q <= round(q / 2^(d+1)) (4.2.1). */
			s32 diff = (s32)mlkem_decompress(y, d) - (s32)x;

			if (diff > Q / 2)
				diff -= Q;
			if (diff < -(Q / 2))
				diff += Q;
			bound &= (u32)(diff < 0 ? -diff : diff) <= (Q + two_d) / (2 * two_d);
		}
		for (u32 y = 0; y < two_d; y++) {
			/* round(q y / 2^d) = floor((2 q y + 2^d) / 2^(d+1)) */
			ok &= mlkem_decompress((u16)y, d) == (2 * Q * y + two_d) / (2 * two_d);
			back &= mlkem_compress(mlkem_decompress((u16)y, d), d) == y;
		}
	}
	check(ok, "Compress or Decompress differs from exact rounding");
	check(bound, "Decompress(Compress(x)) is further from x than FIPS 203 allows");
	check(back, "Compress(Decompress(y)) is not y");
}

/* f * g in Z_q[X]/(X^256 + 1), the slow way. */
static void schoolbook(struct mlkem_poly *h, const struct mlkem_poly *f, const struct mlkem_poly *g)
{
	static u64 acc[2 * MLKEM_N];

	for (int i = 0; i < 2 * MLKEM_N; i++)
		acc[i] = 0;
	for (int i = 0; i < MLKEM_N; i++)
		for (int j = 0; j < MLKEM_N; j++)
			acc[i + j] += (u64)f->c[i] * g->c[j];
	for (int i = 0; i < MLKEM_N; i++)
		h->c[i] = (u16)((acc[i] % Q + Q - acc[i + MLKEM_N] % Q) % Q);
}

static void test_ntt(void)
{
	struct mlkem_poly f, g, h, want, t;

	for (int round = 0; round < 20; round++) {
		random_poly(&f);
		random_poly(&g);
		t = f;
		mlkem_ntt(&t);
		mlkem_ntt_inverse(&t);
		check(poly_equal(&t, &f), "NTT^-1(NTT(f)) is not f");

		struct mlkem_poly fh = f, gh = g;

		mlkem_ntt(&fh);
		mlkem_ntt(&gh);
		mlkem_multiply_ntts(&h, &fh, &gh);
		mlkem_ntt_inverse(&h);
		schoolbook(&want, &f, &g);
		check(poly_equal(&h, &want), "multiplication in NTT form differs from schoolbook");

		mlkem_add(&h, &f, &g);
		mlkem_sub(&h, &h, &g);
		check(poly_equal(&h, &f), "(f + g) - g is not f");
	}
	/* Worst-case coefficients: all q - 1. */
	for (int i = 0; i < MLKEM_N; i++)
		f.c[i] = Q - 1;
	t = f;
	mlkem_ntt(&t);
	mlkem_ntt_inverse(&t);
	check(poly_equal(&t, &f), "NTT round trip fails on coefficients q - 1");
}

static void test_encode(void)
{
	struct mlkem_poly f, g;
	u8 buf[32 * 12];

	for (u32 d = 1; d <= 12; d++) {
		for (int i = 0; i < MLKEM_N; i++)
			f.c[i] = (u16)(d == 12 ? next() % Q : next() % (1u << d));
		mlkem_byte_encode(buf, &f, d);
		mlkem_byte_decode(&g, buf, d);
		check(poly_equal(&f, &g), "ByteDecode(ByteEncode(f)) is not f");
	}
	/* Algorithm 6 with d = 12 reduces mod q: 4095 decodes as 766. */
	for (int i = 0; i < 32 * 12; i++)
		buf[i] = 0xff;
	mlkem_byte_decode(&g, buf, 12);
	check(g.c[0] == 4095 % Q && g.c[255] == 4095 % Q, "ByteDecode_12 does not reduce mod q");
	/* Bit order: coefficient 0 = 1 with d = 1 is bit 0 of byte 0. */
	for (int i = 0; i < MLKEM_N; i++)
		f.c[i] = i == 0 || i == 9;
	mlkem_byte_encode(buf, &f, 1);
	check(buf[0] == 1 && buf[1] == 2 && buf[2] == 0, "ByteEncode bit order");
}

/* Every sampled coefficient is below q: over 256 polynomials (about 150 000 draws, each
 * equal to q with probability 1/4096), a sampler that let q through would show it. */
static void test_sample_range(void)
{
	u8 rho[32];
	struct mlkem_poly a;
	bool ok = true;

	for (int i = 0; i < 32; i++)
		rho[i] = (u8)(i * 11 + 1);
	for (u32 j = 0; j < 16; j++)
		for (u32 i = 0; i < 16; i++) {
			mlkem_sample_ntt(&a, rho, (u8)j, (u8)i);
			for (int k = 0; k < MLKEM_N; k++)
				ok &= a.c[k] < Q;
		}
	check(ok, "SampleNTT gave a coefficient that is not below q");
}

static void print_poly(const char *name, const struct mlkem_poly *f)
{
	printf("%s", name);
	for (int i = 0; i < MLKEM_N; i++)
		printf(" %u", f->c[i]);
	printf("\n");
}

static void gen(void)
{
	u8 rho[32], s[32], prf[64 * 3];
	struct mlkem_poly a;

	for (int i = 0; i < 32; i++) {
		rho[i] = (u8)(i * 5 + 3);
		s[i] = (u8)(200 - i);
	}
	mlkem_sample_ntt(&a, rho, 0, 0);
	print_poly("ntt00", &a);
	mlkem_sample_ntt(&a, rho, 3, 1);
	print_poly("ntt31", &a);
	for (u32 eta = 2; eta <= 3; eta++) {
		mlkem_prf(prf, eta, s, (u8)(eta + 4));
		mlkem_sample_cbd(&a, prf, eta);
		print_poly(eta == 2 ? "cbd2" : "cbd3", &a);
	}
	for (int i = 0; i < MLKEM_N; i++)
		a.c[i] = (u16)((i * i + 7) % Q);
	mlkem_ntt(&a);
	print_poly("ntt", &a);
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

static int vector_cases;

static void run_vector(const char *line)
{
	static u8 a[MLKEM1024_DK_BYTES], b[MLKEM1024_DK_BYTES], c[MLKEM1024_DK_BYTES],
	    d[MLKEM1024_DK_BYTES], ek[MLKEM1024_EK_BYTES], dk[MLKEM1024_DK_BYTES],
	    ct[MLKEM1024_CT_BYTES], ss[MLKEM1024_SS_BYTES];
	const long MAX = MLKEM1024_DK_BYTES;

	if (line_is(line, "keygen")) {
		bool ok = field(line, 2, a, MAX) == 32 && field(line, 3, b, MAX) == 32 &&
			  field(line, 4, c, MAX) == MLKEM1024_EK_BYTES &&
			  field(line, 5, d, MAX) == MLKEM1024_DK_BYTES;

		mlkem1024_keygen(ek, dk, a, b);
		check(ok && bytes_equal(ek, c, MLKEM1024_EK_BYTES) &&
			  bytes_equal(dk, d, MLKEM1024_DK_BYTES),
		      "NIST keygen vector: wrong ek or dk");
	} else if (line_is(line, "encaps")) {
		bool ok =
		    field(line, 2, a, MAX) == MLKEM1024_EK_BYTES && field(line, 3, b, MAX) == 32 &&
		    field(line, 4, c, MAX) == MLKEM1024_CT_BYTES && field(line, 5, d, MAX) == 32;

		check(ok && mlkem1024_encaps(ss, ct, a, b) == 0 &&
			  bytes_equal(ct, c, MLKEM1024_CT_BYTES) && bytes_equal(ss, d, 32),
		      "NIST encaps vector: wrong ciphertext or secret");
	} else if (line_is(line, "decaps")) {
		bool ok = field(line, 2, a, MAX) == MLKEM1024_DK_BYTES &&
			  field(line, 3, b, MAX) == MLKEM1024_CT_BYTES &&
			  field(line, 4, c, MAX) == 32;

		check(ok && mlkem1024_decaps(ss, a, b) == 0 && bytes_equal(ss, c, 32),
		      "NIST decaps vector: wrong secret (or wrong implicit rejection)");
	} else if (line_is(line, "dkcheck") || line_is(line, "ekcheck")) {
		bool is_dk = line[0] == 'd';
		const char *p = line + 8; /* after "dkcheck " / "ekcheck " */

		while (*p && *p != ' ')
			p++; /* the case number */
		bool valid = p[0] == ' ' && p[1] == '1';
		long len = field(line, 3, b, MAX);

		a[0] = valid;
		check(p[0] == ' ' && (p[1] == '0' || p[1] == '1') && p[2] == ' ' &&
			  len == (is_dk ? MLKEM1024_DK_BYTES : MLKEM1024_EK_BYTES) &&
			  (is_dk ? mlkem1024_dk_valid(b) : mlkem1024_ek_valid(b)) == valid,
		      is_dk ? "NIST decapsulation key check: wrong verdict"
			    : "NIST encapsulation key check: wrong verdict");
		/* A rejected key must also make the full operation fail. */
		if (a[0] == 0)
			check(is_dk ? mlkem1024_decaps(ss, b, ct) == -1
				    : mlkem1024_encaps(ss, ct, b, b) == -1,
			      "an operation accepted a key that fails its check");
	} else {
		check(false, "unknown line in the vector file");
	}
	vector_cases++;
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
	check(vector_cases == 28, "the vector file does not hold the expected 28 cases");
}

/* A key pair made here: both sides agree; a changed ciphertext gives another secret. */
static void test_roundtrip(void)
{
	static u8 ek[MLKEM1024_EK_BYTES], dk[MLKEM1024_DK_BYTES], ct[MLKEM1024_CT_BYTES];
	u8 d[32], z[32], m[32], ss1[32], ss2[32];

	for (int round = 0; round < 4; round++) {
		for (int i = 0; i < 32; i++) {
			d[i] = (u8)next();
			z[i] = (u8)next();
			m[i] = (u8)next();
		}
		mlkem1024_keygen(ek, dk, d, z);
		check(mlkem1024_ek_valid(ek) && mlkem1024_dk_valid(dk),
		      "a new key pair fails its checks");
		check(mlkem1024_encaps(ss1, ct, ek, m) == 0 && mlkem1024_decaps(ss2, dk, ct) == 0 &&
			  bytes_equal(ss1, ss2, 32),
		      "encapsulation and decapsulation disagree");
		ct[round * 300] ^= 1;
		check(mlkem1024_decaps(ss2, dk, ct) == 0 && !bytes_equal(ss1, ss2, 32),
		      "a modified ciphertext gave the real secret");
	}
}

int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == 'g') {
		gen();
		return 0;
	}
	test_reduce();
	test_compress();
	test_ntt();
	test_encode();
	test_sample_range();
	test_roundtrip();
	if (argc > 1)
		test_vectors(argv[1]);
	if (failures) {
		printf("mlkem_test: %d failure(s)\n", failures);
		return 1;
	}
	if (argc > 1)
		printf("mlkem_test: all passed, with %d NIST ML-KEM-1024 vectors\n", vector_cases);
	else
		puts("mlkem_test: all passed");
	return 0;
}
