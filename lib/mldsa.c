/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-DSA building blocks, written from NIST FIPS 204 ("Module-Lattice-Based Digital
 * Signature Standard", August 2024); algorithm and section numbers refer to it.
 * Constant time where signing touches secrets: no branch and no memory index depends on
 * a coefficient, and no division touches one (the one division, in div_2gamma2, is by
 * the public gamma2). UseHint branches, but only verification uses it, on public data.
 *
 * Reduction mod q uses q's form 2^23 - 2^13 + 1: 2^23 = 2^13 - 1 (mod q), so the bits
 * above bit 23 can be folded down with a multiplication by 2^13 - 1.
 */

#include "lib/mldsa.h"
#include "lib/sha3.h"

#define ZETA  1753u    /* a primitive 512th root of unity mod q (7.5) */
#define N_INV 8347681u /* 256^-1 mod q, the last step of Algorithm 42 */
#define LOW23 ((1u << 23) - 1)
#define FOLD  ((1u << 13) - 1) /* 2^23 mod q */

/* zetas[m] = ZETA^BitRev8(m) mod q (Appendix B lists the same values). */
static u32 zetas[MLDSA_N];
static bool tables_ready;

/* x - q if x >= q, for x < 2q, without a branch. */
static u32 cond_sub_q(u32 x)
{
	u32 y = x - MLDSA_Q;

	return y + (MLDSA_Q & (0u - (y >> 31)));
}

u32 mldsa_reduce(u64 x)
{
	/* x < 2^46 -> below 2^36 + 2^23 -> below 2^26 + 2^23 -> below 2q (8 462 327). */
	x = (x >> 23) * FOLD + (x & LOW23);
	x = (x >> 23) * FOLD + (x & LOW23);
	x = (x >> 23) * FOLD + (x & LOW23);
	return cond_sub_q((u32)x);
}

static u32 bitrev8(u32 i)
{
	u32 r = 0;

	for (int b = 0; b < 8; b++)
		r |= ((i >> b) & 1u) << (7 - b);
	return r;
}

static void tables(void)
{
	u32 power[MLDSA_N], p = 1;

	if (tables_ready)
		return;
	for (u32 k = 0; k < MLDSA_N; k++) {
		power[k] = p;
		p = mldsa_reduce((u64)p * ZETA);
	}
	for (u32 m = 0; m < MLDSA_N; m++)
		zetas[m] = power[bitrev8(m)];
	tables_ready = true;
}

void mldsa_ntt(struct mldsa_poly *w)
{
	u32 m = 0;

	tables();
	for (u32 len = 128; len >= 1; len /= 2) {
		for (u32 start = 0; start < MLDSA_N; start += 2 * len) {
			u32 z = zetas[++m];

			for (u32 j = start; j < start + len; j++) {
				u32 t = mldsa_reduce((u64)z * w->c[j + len]);

				w->c[j + len] = cond_sub_q(w->c[j] + MLDSA_Q - t);
				w->c[j] = cond_sub_q(w->c[j] + t);
			}
		}
	}
}

void mldsa_ntt_inverse(struct mldsa_poly *w)
{
	u32 m = MLDSA_N;

	tables();
	for (u32 len = 1; len < MLDSA_N; len *= 2) {
		for (u32 start = 0; start < MLDSA_N; start += 2 * len) {
			u32 z = MLDSA_Q - zetas[--m]; /* -zetas[m] */

			for (u32 j = start; j < start + len; j++) {
				u32 t = w->c[j];

				w->c[j] = cond_sub_q(t + w->c[j + len]);
				w->c[j + len] =
				    mldsa_reduce((u64)z * cond_sub_q(t + MLDSA_Q - w->c[j + len]));
			}
		}
	}
	for (u32 j = 0; j < MLDSA_N; j++)
		w->c[j] = mldsa_reduce((u64)w->c[j] * N_INV);
}

void mldsa_multiply_ntt(struct mldsa_poly *c, const struct mldsa_poly *a,
			const struct mldsa_poly *b)
{
	for (u32 i = 0; i < MLDSA_N; i++)
		c->c[i] = mldsa_reduce((u64)a->c[i] * b->c[i]);
}

void mldsa_add(struct mldsa_poly *c, const struct mldsa_poly *a, const struct mldsa_poly *b)
{
	for (u32 i = 0; i < MLDSA_N; i++)
		c->c[i] = cond_sub_q(a->c[i] + b->c[i]);
}

void mldsa_sub(struct mldsa_poly *c, const struct mldsa_poly *a, const struct mldsa_poly *b)
{
	for (u32 i = 0; i < MLDSA_N; i++)
		c->c[i] = cond_sub_q(a->c[i] + MLDSA_Q - b->c[i]);
}

/* r mod+- 2^k: the representative of r mod 2^k in (-2^(k-1), 2^(k-1)]. */
static s32 mod_pm_pow2(u32 r, u32 k)
{
	u32 half = 1u << (k - 1);
	u32 low = r & ((1u << k) - 1);
	/* low > half: subtract 2^k. */
	u32 over = (half - low) >> 31;

	return (s32)low - (s32)(over << k);
}

void mldsa_power2round(u32 r, u32 *r1, s32 *r0)
{
	s32 low = mod_pm_pow2(r, MLDSA_D);

	*r0 = low;
	*r1 = (u32)((s32)r - low) >> MLDSA_D;
}

/*
 * floor(x / (2 gamma2)) for x < q by multiplication: with M = ceil(2^k / (2 gamma2)),
 * floor(x * M / 2^k) is exact when x * (M * 2 gamma2 - 2^k) < 2^k; k = 48 leaves
 * ample room for x < 2^23 (checked for every x below q by tests/mldsa_test.c).
 */
#define DIV_SHIFT 48u

static u32 div_2gamma2(u32 x, u32 gamma2)
{
	u64 two_g = 2ull * gamma2;
	u64 m = ((1ull << DIV_SHIFT) + two_g - 1) / two_g; /* a constant per gamma2 */

	return (u32)(((u64)x * m) >> DIV_SHIFT);
}

void mldsa_decompose(u32 r, u32 gamma2, u32 *r1, s32 *r0)
{
	u32 two_g = 2 * gamma2;
	/* r0 = r mod+- 2 gamma2, then r1 = (r - r0) / (2 gamma2). */
	u32 q1 = div_2gamma2(r, gamma2);
	u32 low = r - q1 * two_g;	 /* r mod 2 gamma2 */
	u32 over = (gamma2 - low) >> 31; /* low > gamma2 */
	s32 low_pm = (s32)low - (s32)(over * two_g);
	u32 high = q1 + over;
	/* r - r0 = q - 1 wraps around: r1 = 0 and r0 = r0 - 1 (Algorithm 36, step 3). */
	u32 wrap = 0u - (u32)(((u32)r - (u32)low_pm) == MLDSA_Q - 1);

	*r1 = high & ~wrap;
	*r0 = low_pm - (s32)(wrap & 1u);
}

u32 mldsa_high_bits(u32 r, u32 gamma2)
{
	u32 r1;
	s32 r0;

	mldsa_decompose(r, gamma2, &r1, &r0);
	return r1;
}

s32 mldsa_low_bits(u32 r, u32 gamma2)
{
	u32 r1;
	s32 r0;

	mldsa_decompose(r, gamma2, &r1, &r0);
	return r0;
}

u32 mldsa_make_hint(u32 z, u32 r, u32 gamma2)
{
	u32 r1 = mldsa_high_bits(r, gamma2);
	u32 v1 = mldsa_high_bits(cond_sub_q(r + z), gamma2);

	return r1 != v1;
}

u32 mldsa_use_hint(u32 h, u32 r, u32 gamma2)
{
	u32 m = (MLDSA_Q - 1) / (2 * gamma2);
	u32 r1;
	s32 r0;

	mldsa_decompose(r, gamma2, &r1, &r0);
	if (h && r0 > 0)
		return r1 + 1 == m ? 0 : r1 + 1;
	if (h)
		return r1 == 0 ? m - 1 : r1 - 1;
	return r1;
}

u32 mldsa_norm_at_least(const struct mldsa_poly *w, u32 bound)
{
	u32 bad = 0;

	for (u32 i = 0; i < MLDSA_N; i++) {
		u32 x = w->c[i];
		/* |x mod+- q|: x for x <= (q - 1) / 2, else q - x */
		u32 big = (u32)((s32)((MLDSA_Q - 1) / 2 - x) >> 31);
		u32 mag = (x & ~big) | ((MLDSA_Q - x) & big);

		bad |= (u32)((s32)(bound - 1 - mag) >> 31);
	}
	return bad & 1u;
}

/* Encoding (7.1) */

void mldsa_simple_bit_pack(u8 *out, const struct mldsa_poly *w, u32 bits)
{
	u32 bit = 0;

	for (u32 k = 0; k < 32 * bits; k++)
		out[k] = 0;
	for (u32 i = 0; i < MLDSA_N; i++)
		for (u32 j = 0; j < bits; j++, bit++)
			out[bit / 8] |= (u8)(((w->c[i] >> j) & 1u) << (bit % 8));
}

void mldsa_simple_bit_unpack(struct mldsa_poly *w, const u8 *in, u32 bits)
{
	u32 bit = 0;

	for (u32 i = 0; i < MLDSA_N; i++) {
		u32 v = 0;

		for (u32 j = 0; j < bits; j++, bit++)
			v |= (u32)((in[bit / 8] >> (bit % 8)) & 1u) << j;
		w->c[i] = v;
	}
}

void mldsa_bit_pack(u8 *out, const struct mldsa_poly *w, u32 b, u32 bits)
{
	struct mldsa_poly t;

	/* b - w mod q, in [0, a + b] for w in [-a, b] */
	for (u32 i = 0; i < MLDSA_N; i++)
		t.c[i] = cond_sub_q(b + MLDSA_Q - w->c[i]);
	mldsa_simple_bit_pack(out, &t, bits);
	for (u32 i = 0; i < MLDSA_N; i++)
		t.c[i] = 0;
}

void mldsa_bit_unpack(struct mldsa_poly *w, const u8 *in, u32 b, u32 bits)
{
	mldsa_simple_bit_unpack(w, in, bits);
	/* b - z mod q; z < 2^bits <= 2^20 < q, so b + q - z < 2q */
	for (u32 i = 0; i < MLDSA_N; i++)
		w->c[i] = cond_sub_q(b + MLDSA_Q - w->c[i]);
}

void mldsa_hint_pack(u8 *y, const struct mldsa_poly *h, u32 k, u32 omega)
{
	u32 index = 0;

	for (u32 i = 0; i < omega + k; i++)
		y[i] = 0;
	for (u32 i = 0; i < k; i++) {
		for (u32 j = 0; j < MLDSA_N; j++)
			if (h[i].c[j] && index < omega)
				y[index++] = (u8)j;
		y[omega + i] = (u8)index;
	}
}

bool mldsa_hint_valid(const u8 *y, u32 k, u32 omega)
{
	u32 index = 0;

	for (u32 i = 0; i < k; i++) {
		u32 end = y[omega + i];

		if (end < index || end > omega)
			return false;
		for (u32 first = index; index < end; index++)
			/* positions strictly increasing within one polynomial */
			if (index > first && y[index - 1] >= y[index])
				return false;
	}
	for (; index < omega; index++)
		if (y[index] != 0)
			return false;
	return true;
}

void mldsa_hint_row(struct mldsa_poly *h, const u8 *y, u32 i, u32 omega)
{
	u32 first = i == 0 ? 0 : y[omega + i - 1];

	for (u32 j = 0; j < MLDSA_N; j++)
		h->c[j] = 0;
	for (u32 index = first; index < y[omega + i]; index++)
		h->c[y[index]] = 1;
}

int mldsa_hint_unpack(struct mldsa_poly *h, const u8 *y, u32 k, u32 omega)
{
	if (!mldsa_hint_valid(y, k, omega))
		return -1;
	for (u32 i = 0; i < k; i++)
		mldsa_hint_row(&h[i], y, i, omega);
	return 0;
}

/* Sampling (7.3). The rejection loops run on public seeds (A, the challenge) or stop
 * after a number of draws that tells nothing about the accepted values (s1, s2), as
 * FIPS 204 intends (3.6.3). */

void mldsa_rej_ntt_poly(struct mldsa_poly *a, const u8 rho[32], u8 s, u8 r)
{
	struct sha3_ctx c;
	u8 b[3];
	u32 j = 0;

	shake128_init(&c);
	sha3_absorb(&c, rho, 32);
	sha3_absorb(&c, &s, 1);
	sha3_absorb(&c, &r, 1);
	while (j < MLDSA_N) {
		sha3_squeeze(&c, b, 3);
		/* CoeffFromThreeBytes (Algorithm 14): the top bit of the third byte is dropped */
		u32 z = (u32)b[0] | (u32)b[1] << 8 | (u32)(b[2] & 0x7f) << 16;

		if (z < MLDSA_Q)
			a->c[j++] = z;
	}
	sha3_wipe(&c);
}

/* CoeffFromHalfByte (Algorithm 15): eta - (b mod 5) for eta 2 and b < 15, eta - b for
 * eta 4 and b < 9, as a value mod q; returns false if b is rejected. */
static bool coeff_from_half_byte(u32 b, u32 eta, u32 *out)
{
	if (eta == 2 && b < 15) {
		*out = cond_sub_q(2 + MLDSA_Q - b % 5);
		return true;
	}
	if (eta == 4 && b < 9) {
		*out = cond_sub_q(4 + MLDSA_Q - b);
		return true;
	}
	return false;
}

void mldsa_rej_bounded_poly(struct mldsa_poly *a, const u8 rho[64], u16 index, u32 eta)
{
	struct sha3_ctx c;
	u8 idx[2] = {(u8)index, (u8)(index >> 8)}, z;
	u32 j = 0, v;

	shake256_init(&c);
	sha3_absorb(&c, rho, 64);
	sha3_absorb(&c, idx, 2);
	while (j < MLDSA_N) {
		sha3_squeeze(&c, &z, 1);
		if (coeff_from_half_byte(z & 15u, eta, &v))
			a->c[j++] = v;
		if (j < MLDSA_N && coeff_from_half_byte(z >> 4, eta, &v))
			a->c[j++] = v;
	}
	sha3_wipe(&c);
	z = 0;
}

void mldsa_expand_mask_poly(struct mldsa_poly *y, const u8 rho[64], u16 index, u32 gamma1_bits)
{
	struct sha3_ctx c;
	u8 idx[2] = {(u8)index, (u8)(index >> 8)};
	u8 v[32 * 20];
	u32 bits = gamma1_bits + 1; /* 1 + bitlen(gamma1 - 1) */

	shake256_init(&c);
	sha3_absorb(&c, rho, 64);
	sha3_absorb(&c, idx, 2);
	sha3_squeeze(&c, v, 32 * bits);
	sha3_wipe(&c);
	mldsa_bit_unpack(y, v, 1u << gamma1_bits, bits);
	for (u32 i = 0; i < sizeof(v); i++)
		((volatile u8 *)v)[i] = 0;
}

void mldsa_sample_in_ball(struct mldsa_poly *c, const u8 *seed, usize seed_len, u32 tau)
{
	struct sha3_ctx ctx;
	u8 s[8], j;
	u64 signs = 0;

	for (u32 i = 0; i < MLDSA_N; i++)
		c->c[i] = 0;
	shake256_init(&ctx);
	sha3_absorb(&ctx, seed, seed_len);
	sha3_squeeze(&ctx, s, 8);
	for (int b = 0; b < 8; b++)
		signs |= (u64)s[b] << (8 * b);
	for (u32 i = MLDSA_N - tau; i < MLDSA_N; i++) {
		do
			sha3_squeeze(&ctx, &j, 1);
		while (j > i);
		c->c[i] = c->c[j];
		/* (-1)^h[i + tau - 256] */
		c->c[j] = (signs >> (i + tau - MLDSA_N)) & 1u ? MLDSA_Q - 1 : 1;
	}
	sha3_wipe(&ctx);
}
