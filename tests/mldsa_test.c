/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for the ML-DSA building blocks (lib/mldsa.c). Without arguments: the
 * reduction on edge cases and a million random products; Power2Round, Decompose (both
 * gamma2 values), HighBits and LowBits for every value below q against reference versions
 * written straight from FIPS 204's Algorithms 35 and 36 (with divisions and branches);
 * the hint property of 2.4 (UseHint(MakeHint(z, r), r) = HighBits(r + z) for small z);
 * NTT round trips and multiplication in NTT form against schoolbook multiplication mod
 * X^256 + 1; bit packing round trips; hint packing round trips and the rejection of every
 * kind of malformed hint encoding (Algorithm 21). With "gen": prints NTT and sampling
 * outputs (RejNTTPoly, RejBoundedPoly, ExpandMask, SampleInBall) and packed bytes for fixed
 * inputs, which tests/mldsa_test.sh compares with a Python implementation of the same
 * FIPS 204 algorithms.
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

/* The infinity norm check at its edges: a coefficient of magnitude bound - 1 passes and
 * one of magnitude bound fails, positive or negative (q - x), at either end of the
 * polynomial, for the bounds signing and verification use. */
static void test_norm(void)
{
	static const u32 bounds[] = {
	    1, 120, (1u << 19) - 120, (Q - 1) / 32 - 120, (Q - 1) / 32, (Q - 1) / 2};
	struct mldsa_poly w;

	for (u32 b = 0; b < sizeof(bounds) / sizeof(bounds[0]); b++) {
		u32 bound = bounds[b];

		for (int i = 0; i < MLDSA_N; i++)
			w.c[i] = 0;
		check(mldsa_norm_at_least(&w, bound) == 0, "norm: zero polynomial at the bound");
		for (int pos = 0; pos < MLDSA_N; pos += MLDSA_N - 1) {
			w.c[pos] = bound - 1;
			check(mldsa_norm_at_least(&w, bound) == 0, "norm: bound - 1 rejected");
			w.c[pos] = Q - (bound - 1);
			check(bound == 1 || mldsa_norm_at_least(&w, bound) == 0,
			      "norm: -(bound - 1) rejected");
			w.c[pos] = bound;
			check(mldsa_norm_at_least(&w, bound) == 1, "norm: bound accepted");
			w.c[pos] = Q - bound;
			check(mldsa_norm_at_least(&w, bound) == 1, "norm: -bound accepted");
			w.c[pos] = 0;
		}
	}
}

static void test_packing(void)
{
	struct mldsa_poly w, v;
	u8 buf[32 * 20];
	/* (b, bits): eta = 2 and 4, t0 (2^12), z (gamma1 = 2^17 and 2^19) */
	u32 cases[5][2] = {{2, 3}, {4, 4}, {1u << 12, 13}, {1u << 17, 18}, {1u << 19, 20}};

	for (int k = 0; k < 5; k++) {
		u32 b = cases[k][0], bits = cases[k][1];
		u32 a = b == (1u << 12) || b >= (1u << 17) ? b - 1 : b; /* range [-a, b] */

		for (int i = 0; i < MLDSA_N; i++) {
			u32 x = next() % (a + b + 1); /* b - w */
			w.c[i] = (b + Q - x) % Q;
		}
		mldsa_bit_pack(buf, &w, b, bits);
		mldsa_bit_unpack(&v, buf, b, bits);
		check(poly_equal(&w, &v), "BitUnpack(BitPack(w)) is not w");
	}
	for (u32 bits = 4; bits <= 10; bits += 6) {
		for (int i = 0; i < MLDSA_N; i++)
			w.c[i] = next() % (1u << bits);
		mldsa_simple_bit_pack(buf, &w, bits);
		mldsa_simple_bit_unpack(&v, buf, bits);
		check(poly_equal(&w, &v), "SimpleBitUnpack(SimpleBitPack(w)) is not w");
	}
}

#define K     8
#define OMEGA 75

static void test_hints_packing(void)
{
	static struct mldsa_poly h[K], g[K];
	u8 y[OMEGA + K], bad[OMEGA + K];
	int ones = 0;

	for (int i = 0; i < K; i++)
		for (int j = 0; j < MLDSA_N; j++) {
			h[i].c[j] = ones < OMEGA && next() % 30 == 0;
			ones += h[i].c[j];
		}
	mldsa_hint_pack(y, h, K, OMEGA);
	check(mldsa_hint_unpack(g, y, K, OMEGA) == 0, "a valid hint encoding was rejected");
	bool same = true;

	for (int i = 0; i < K; i++)
		same &= poly_equal(&h[i], &g[i]);
	check(same, "HintBitUnpack(HintBitPack(h)) is not h");

	/* A small, known set: h[0] has ones at 5 and 9, h[1] at 3; nothing else. Encoded:
	 * positions 5, 9, 3, then zero padding to omega, then the counts 2, 3, 3, ..., 3. */
	for (int i = 0; i < K; i++)
		for (int j = 0; j < MLDSA_N; j++)
			h[i].c[j] = 0;
	h[0].c[5] = h[0].c[9] = h[1].c[3] = 1;
	mldsa_hint_pack(y, h, K, OMEGA);
	check(y[0] == 5 && y[1] == 9 && y[2] == 3 && y[3] == 0 && y[OMEGA] == 2 &&
		  y[OMEGA + 1] == 3 && y[OMEGA + K - 1] == 3,
	      "HintBitPack layout");
	check(mldsa_hint_unpack(g, y, K, OMEGA) == 0 && g[0].c[5] && g[0].c[9] && g[1].c[3] &&
		  !g[0].c[3] && !g[2].c[3],
	      "the small hint set does not unpack");

	/* Each kind of malformed encoding must be rejected (Algorithm 21), one rule each. */
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	bad[OMEGA - 1] = 1; /* padding not zero */
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "non-zero hint padding was accepted");
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	bad[OMEGA + 1] = 1; /* h[1]'s count 1 below h[0]'s 2 */
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "a decreasing hint count was accepted");
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	bad[1] = 5; /* h[0]: 5, 5 */
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "a repeated hint position was accepted");
	bad[1] = 4; /* h[0]: 5, 4 */
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "decreasing hint positions were accepted");
	/* Positions 0, 1, ..., omega - 1 in order and a first count of omega + 1: valid except
	 * that the count runs past omega into the count bytes themselves. */
	for (int i = 0; i < OMEGA; i++)
		bad[i] = (u8)i;
	for (int i = 0; i < K; i++)
		bad[OMEGA + i] = (u8)(OMEGA + 1);
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "a hint count past omega was accepted");

	/* The same rules on the random set. */
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	bad[OMEGA] = (u8)(OMEGA + 1); /* a count past omega */
	check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1, "a hint count past omega was accepted");
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	bad[OMEGA + 1] = (u8)(bad[OMEGA] - 1); /* counts going down */
	check(bad[OMEGA] == 0 || mldsa_hint_unpack(g, bad, K, OMEGA) == -1,
	      "decreasing hint counts were accepted");
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	if (bad[OMEGA] >= 2) {
		u8 t = bad[0];

		bad[0] = bad[1]; /* positions out of order */
		bad[1] = t;
		check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1,
		      "unordered hint positions were accepted");
		bad[1] = bad[0]; /* a repeated position */
		check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1,
		      "a repeated hint position was accepted");
	}
	for (int i = 0; i < OMEGA + K; i++)
		bad[i] = y[i];
	if (ones < OMEGA) {
		bad[OMEGA - 1] = 1; /* padding not zero */
		check(mldsa_hint_unpack(g, bad, K, OMEGA) == -1,
		      "non-zero hint padding was accepted");
	}
}

static void print_poly(const char *name, const struct mldsa_poly *f)
{
	printf("%s", name);
	for (int i = 0; i < MLDSA_N; i++)
		printf(" %u", f->c[i]);
	printf("\n");
}

static void gen(void)
{
	struct mldsa_poly a;

	for (int i = 0; i < MLDSA_N; i++)
		a.c[i] = (u32)(((u64)i * i * 7919 + 13) % Q);
	mldsa_ntt(&a);
	print_poly("ntt", &a);

	u8 rho[64], packed[32 * 20];

	for (int i = 0; i < 64; i++)
		rho[i] = (u8)(i * 13 + 5);
	mldsa_rej_ntt_poly(&a, rho, 3, 6);
	print_poly("rejntt", &a);
	mldsa_rej_bounded_poly(&a, rho, 9, 2);
	print_poly("bounded2", &a);
	mldsa_rej_bounded_poly(&a, rho, 300, 4);
	print_poly("bounded4", &a);
	mldsa_expand_mask_poly(&a, rho, 7, 19);
	print_poly("mask19", &a);
	mldsa_expand_mask_poly(&a, rho, 1000, 17);
	print_poly("mask17", &a);
	mldsa_sample_in_ball(&a, rho, 64, 60);
	print_poly("ball60", &a);
	mldsa_sample_in_ball(&a, rho, 32, 39);
	print_poly("ball39", &a);
	mldsa_bit_pack(packed, &a, 2, 3);
	printf("pack");
	for (int i = 0; i < 32 * 3; i++)
		printf(" %u", packed[i]);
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
	test_norm();
	test_packing();
	test_hints_packing();
	if (failures) {
		printf("mldsa_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("mldsa_test: all passed");
	return 0;
}
