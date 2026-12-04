/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the ML-KEM building blocks (lib/mlkem.c). Without arguments: the
 * reduction for every input below 2^24, Compress and Decompress for every input and
 * every d against exact rational arithmetic (and the error bound of FIPS 203, 4.2.1),
 * sampled coefficients below q, the NTT's inverse, multiplication in NTT form
 * against schoolbook multiplication mod X^256 + 1, and the byte encoding. With "gen":
 * prints sampling and NTT outputs for fixed inputs, which tests/mlkem_test.sh compares
 * with a separate Python implementation of the same FIPS 203 algorithms.
 */

#include "lib/mlkem.h"

int puts(const char *s);
int printf(const char *fmt, ...);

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
	if (failures) {
		printf("mlkem_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("mlkem_test: all passed");
	return 0;
}
