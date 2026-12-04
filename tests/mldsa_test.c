/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the ML-DSA building blocks (lib/mldsa.c). Without arguments: the
 * reduction on edge cases and a million random products; Power2Round, Decompose (both
 * gamma2 values), HighBits and LowBits for every value below q against reference versions
 * written straight from FIPS 204's Algorithms 35 and 36 (with divisions and branches);
 * the hint property of 2.4 (UseHint(MakeHint(z, r), r) = HighBits(r + z) for small z);
 * NTT round trips and multiplication in NTT form against schoolbook multiplication mod
 * X^256 + 1. With "gen": prints NTT outputs for fixed inputs, which tests/mldsa_test.sh
 * compares with a Python implementation of Algorithm 41.
 */

#include "lib/mldsa.h"

int puts(const char *s);
int printf(const char *fmt, ...);

#define Q MLDSA_Q

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("mldsa_test: FAILED: %s\n", what);
		failures++;
	}
}

static u64 lcg_state = 0x9e3779b97f4a7c15ull;

static u32 next(void)
{
	lcg_state = lcg_state * 6364136223846793005ull + 1442695040888963407ull;
	return (u32)(lcg_state >> 33);
}

static void random_poly(struct mldsa_poly *f)
{
	for (int i = 0; i < MLDSA_N; i++)
		f->c[i] = next() % Q;
}

static bool poly_equal(const struct mldsa_poly *a, const struct mldsa_poly *b)
{
	for (int i = 0; i < MLDSA_N; i++)
		if (a->c[i] != b->c[i])
			return false;
	return true;
}

static void test_reduce(void)
{
	bool ok = true;
	u64 edges[] = {0,
		       1,
		       Q - 1,
		       Q,
		       Q + 1,
		       2ull * Q - 1,
		       2ull * Q,
		       (u64)(Q - 1) * (Q - 1),
		       (1ull << 46) - 1,
		       (1ull << 23),
		       (1ull << 23) - 1,
		       (1ull << 36) + (1ull << 23)};

	for (unsigned i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
		ok &= mldsa_reduce(edges[i]) == edges[i] % Q;
	for (int i = 0; i < 1000000; i++) {
		u64 x = ((u64)next() << 23 ^ next()) & ((1ull << 46) - 1);

		ok &= mldsa_reduce(x) == x % Q;
	}
	check(ok, "mldsa_reduce differs from x mod q");
}

/* Reference r mod+- m for even m: in (-m/2, m/2]. */
static s32 ref_mod_pm(u32 r, u32 m)
{
	u32 low = r % m;

	return low > m / 2 ? (s32)low - (s32)m : (s32)low;
}

static void test_rounding(void)
{
	bool p2r = true, dec = true, ranges = true;
	u32 gammas[2] = {MLDSA_GAMMA2_32, MLDSA_GAMMA2_88};

	for (u32 r = 0; r < Q; r++) {
		u32 r1;
		s32 r0;

		/* Algorithm 35 */
		mldsa_power2round(r, &r1, &r0);
		s32 want0 = ref_mod_pm(r, 1u << MLDSA_D);

		p2r &= r0 == want0 && r1 == (u32)((s32)r - want0) >> MLDSA_D;
		ranges &= r0 > -(1 << 12) && r0 <= (1 << 12);

		for (int g = 0; g < 2; g++) {
			u32 gamma2 = gammas[g];
			/* Algorithm 36, as written */
			s32 w0 = ref_mod_pm(r, 2 * gamma2);
			u32 w1;

			if ((s32)r - w0 == (s32)Q - 1) {
				w1 = 0;
				w0 = w0 - 1;
			} else {
				w1 = (u32)((s32)r - w0) / (2 * gamma2);
			}
			mldsa_decompose(r, gamma2, &r1, &r0);
			dec &= r1 == w1 && r0 == w0 && mldsa_high_bits(r, gamma2) == w1 &&
			       mldsa_low_bits(r, gamma2) == w0;
			ranges &=
			    r1 < (Q - 1) / (2 * gamma2) && r0 >= -(s32)gamma2 && r0 <= (s32)gamma2;
		}
	}
	check(p2r, "Power2Round differs from Algorithm 35");
	check(dec, "Decompose, HighBits or LowBits differs from Algorithm 36");
	check(ranges, "a rounding result is out of its range");
}

static void test_hints(void)
{
	u32 gammas[2] = {MLDSA_GAMMA2_32, MLDSA_GAMMA2_88};
	bool ok = true;

	for (int g = 0; g < 2; g++) {
		u32 gamma2 = gammas[g];

		for (int i = 0; i < 300000; i++) {
			u32 r = next() % Q;
			/* z in [-gamma2, gamma2], as a value mod q */
			s32 zs = (s32)(next() % (2 * gamma2 + 1)) - (s32)gamma2;
			u32 z = zs < 0 ? (u32)(zs + (s32)Q) : (u32)zs;
			u32 h = mldsa_make_hint(z, r, gamma2);

			ok &= mldsa_use_hint(h, r, gamma2) == mldsa_high_bits((r + z) % Q, gamma2);
		}
	}
	check(ok, "UseHint(MakeHint(z, r), r) is not HighBits(r + z)");
}

/* f * g in Z_q[X]/(X^256 + 1), the slow way. */
static void schoolbook(struct mldsa_poly *h, const struct mldsa_poly *f, const struct mldsa_poly *g)
{
	static u64 acc[2 * MLDSA_N];

	for (int i = 0; i < 2 * MLDSA_N; i++)
		acc[i] = 0;
	for (int i = 0; i < MLDSA_N; i++)
		for (int j = 0; j < MLDSA_N; j++)
			acc[i + j] = (acc[i + j] + (u64)f->c[i] * g->c[j]) % Q;
	for (int i = 0; i < MLDSA_N; i++)
		h->c[i] = (u32)((acc[i] + Q - acc[i + MLDSA_N]) % Q);
}

static void test_ntt(void)
{
	struct mldsa_poly f, g, h, want, t;

	for (int round = 0; round < 10; round++) {
		random_poly(&f);
		random_poly(&g);
		t = f;
		mldsa_ntt(&t);
		mldsa_ntt_inverse(&t);
		check(poly_equal(&t, &f), "NTT^-1(NTT(f)) is not f");

		struct mldsa_poly fh = f, gh = g;

		mldsa_ntt(&fh);
		mldsa_ntt(&gh);
		mldsa_multiply_ntt(&h, &fh, &gh);
		mldsa_ntt_inverse(&h);
		schoolbook(&want, &f, &g);
		check(poly_equal(&h, &want), "multiplication in NTT form differs from schoolbook");

		mldsa_add(&h, &f, &g);
		mldsa_sub(&h, &h, &g);
		check(poly_equal(&h, &f), "(f + g) - g is not f");
	}
	for (int i = 0; i < MLDSA_N; i++)
		f.c[i] = Q - 1;
	t = f;
	mldsa_ntt(&t);
	mldsa_ntt_inverse(&t);
	check(poly_equal(&t, &f), "NTT round trip fails on coefficients q - 1");
}

static void gen(void)
{
	struct mldsa_poly a;

	for (int i = 0; i < MLDSA_N; i++)
		a.c[i] = (u32)(((u64)i * i * 7919 + 13) % Q);
	mldsa_ntt(&a);
	printf("ntt");
	for (int i = 0; i < MLDSA_N; i++)
		printf(" %u", a.c[i]);
	printf("\n");
}

int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == 'g') {
		gen();
		return 0;
	}
	test_reduce();
	test_rounding();
	test_hints();
	test_ntt();
	if (failures) {
		printf("mldsa_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("mldsa_test: all passed");
	return 0;
}
