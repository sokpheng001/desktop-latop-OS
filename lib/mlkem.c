/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-KEM building blocks, written from NIST FIPS 203 ("Module-Lattice-Based
 * Key-Encapsulation Mechanism Standard", August 2024); algorithm and section numbers
 * below refer to it. Constant time: no branch and no memory index depends on a
 * coefficient, and nothing divides (division time varies on some CPUs). The only
 * data-dependent loop is SampleNTT's rejection sampling, which works on public data.
 */

#include "lib/mlkem.h"
#include "lib/sha3.h"

#define ZETA	      17u	 /* a primitive 256th root of unity mod q (4.3) */
#define N_INV	      3303u	 /* 128^-1 mod q, the last step of Algorithm 10 */
#define BARRETT_SHIFT 36u	 /* floor(x * BARRETT_M / 2^36) = floor(x / q) ... */
#define BARRETT_M     20642679ul /* ... = ceil(2^36 / q), exact for x < 2^24 */

/* zetas[i] = ZETA^BitRev7(i), gammas[i] = ZETA^(2 * BitRev7(i) + 1), mod q. */
static u16 zetas[128], gammas[128];
static bool tables_ready;

static u32 bitrev7(u32 i)
{
	u32 r = 0;

	for (int b = 0; b < 7; b++)
		r |= ((i >> b) & 1u) << (6 - b);
	return r;
}

u32 mlkem_reduce(u32 x)
{
	u32 quotient = (u32)(((u64)x * BARRETT_M) >> BARRETT_SHIFT);

	return x - quotient * MLKEM_Q;
}

/* x - q if x >= q, for x < 2q, without a branch. */
static u32 cond_sub_q(u32 x)
{
	u32 y = x - MLKEM_Q;

	return y + (MLKEM_Q & (0u - (y >> 31)));
}

static void tables(void)
{
	u16 power[256];
	u32 p = 1;

	if (tables_ready)
		return;
	for (u32 k = 0; k < 256; k++) {
		power[k] = (u16)p;
		p = mlkem_reduce(p * ZETA);
	}
	for (u32 i = 0; i < 128; i++) {
		zetas[i] = power[bitrev7(i)];
		gammas[i] = power[2 * bitrev7(i) + 1];
	}
	tables_ready = true;
}

void mlkem_ntt(struct mlkem_poly *f)
{
	u32 i = 1;

	tables();
	for (u32 len = 128; len >= 2; len /= 2) {
		for (u32 start = 0; start < MLKEM_N; start += 2 * len) {
			u32 zeta = zetas[i++];

			for (u32 j = start; j < start + len; j++) {
				u32 t = mlkem_reduce(zeta * f->c[j + len]);

				f->c[j + len] = (u16)cond_sub_q(f->c[j] + MLKEM_Q - t);
				f->c[j] = (u16)cond_sub_q(f->c[j] + t);
			}
		}
	}
}

void mlkem_ntt_inverse(struct mlkem_poly *f)
{
	u32 i = 127;

	tables();
	for (u32 len = 2; len <= 128; len *= 2) {
		for (u32 start = 0; start < MLKEM_N; start += 2 * len) {
			u32 zeta = zetas[i--];

			for (u32 j = start; j < start + len; j++) {
				u32 t = f->c[j];

				f->c[j] = (u16)cond_sub_q(t + f->c[j + len]);
				/* Reduced first, so the product stays below 2^24, the range
				 * mlkem_reduce promises (it is exact somewhat beyond). */
				u32 diff = cond_sub_q(f->c[j + len] + MLKEM_Q - t);

				f->c[j + len] = (u16)mlkem_reduce(zeta * diff);
			}
		}
	}
	for (u32 j = 0; j < MLKEM_N; j++)
		f->c[j] = (u16)mlkem_reduce(f->c[j] * N_INV);
}

void mlkem_multiply_ntts(struct mlkem_poly *h, const struct mlkem_poly *f,
			 const struct mlkem_poly *g)
{
	tables();
	for (u32 i = 0; i < 128; i++) {
		u32 a0 = f->c[2 * i], a1 = f->c[2 * i + 1];
		u32 b0 = g->c[2 * i], b1 = g->c[2 * i + 1];
		/* BaseCaseMultiply (Algorithm 12), gamma = ZETA^(2 BitRev7(i) + 1). */
		u32 a1b1 = mlkem_reduce(a1 * b1);

		h->c[2 * i] =
		    (u16)cond_sub_q(mlkem_reduce(a0 * b0) + mlkem_reduce(a1b1 * gammas[i]));
		h->c[2 * i + 1] = (u16)cond_sub_q(mlkem_reduce(a0 * b1) + mlkem_reduce(a1 * b0));
	}
}

void mlkem_add(struct mlkem_poly *h, const struct mlkem_poly *f, const struct mlkem_poly *g)
{
	for (u32 j = 0; j < MLKEM_N; j++)
		h->c[j] = (u16)cond_sub_q((u32)f->c[j] + g->c[j]);
}

void mlkem_sub(struct mlkem_poly *h, const struct mlkem_poly *f, const struct mlkem_poly *g)
{
	for (u32 j = 0; j < MLKEM_N; j++)
		h->c[j] = (u16)cond_sub_q((u32)f->c[j] + MLKEM_Q - g->c[j]);
}

/* Compress_d(x) = round(2^d / q * x) mod 2^d = floor((x * 2^d + q/2) / q) mod 2^d;
 * the numerator is below 3329 * 2^11 + 1664 < 2^24, so mlkem_reduce's quotient is exact. */
u16 mlkem_compress(u16 x, u32 d)
{
	u32 n = ((u32)x << d) + MLKEM_Q / 2;
	u32 quotient = (u32)(((u64)n * BARRETT_M) >> BARRETT_SHIFT);

	return (u16)(quotient & ((1u << d) - 1));
}

/* Decompress_d(y) = round(q / 2^d * y) = floor((y * q + 2^(d-1)) / 2^d). */
u16 mlkem_decompress(u16 y, u32 d)
{
	return (u16)(((u32)y * MLKEM_Q + (1u << (d - 1))) >> d);
}

void mlkem_byte_encode(u8 *out, const struct mlkem_poly *f, u32 d)
{
	u32 bit = 0;

	for (u32 k = 0; k < 32 * d; k++)
		out[k] = 0;
	/* Bit j of coefficient i goes to bit i * d + j of the output, least significant
	 * first (Algorithms 5 and 3). */
	for (u32 i = 0; i < MLKEM_N; i++)
		for (u32 j = 0; j < d; j++, bit++)
			out[bit / 8] |= (u8)(((f->c[i] >> j) & 1u) << (bit % 8));
}

void mlkem_byte_decode(struct mlkem_poly *f, const u8 *in, u32 d)
{
	u32 bit = 0;

	for (u32 i = 0; i < MLKEM_N; i++) {
		u32 v = 0;

		for (u32 j = 0; j < d; j++, bit++)
			v |= (u32)((in[bit / 8] >> (bit % 8)) & 1u) << j;
		/* d = 12: v < 4096 < 2q, so one conditional subtraction is mod q. */
		f->c[i] = (u16)(d == 12 ? cond_sub_q(v) : v);
	}
}

void mlkem_sample_ntt(struct mlkem_poly *a, const u8 rho[32], u8 j, u8 i)
{
	struct sha3_ctx c;
	u8 b[3];
	u32 n = 0;

	shake128_init(&c);
	sha3_absorb(&c, rho, 32);
	sha3_absorb(&c, &j, 1);
	sha3_absorb(&c, &i, 1);
	while (n < MLKEM_N) {
		sha3_squeeze(&c, b, 3);
		u32 d1 = b[0] + 256u * (b[1] & 15u);
		u32 d2 = (b[1] >> 4) + 16u * b[2];

		if (d1 < MLKEM_Q)
			a->c[n++] = (u16)d1;
		if (d2 < MLKEM_Q && n < MLKEM_N)
			a->c[n++] = (u16)d2;
	}
	sha3_wipe(&c);
}

void mlkem_sample_cbd(struct mlkem_poly *f, const u8 *in, u32 eta)
{
	for (u32 i = 0; i < MLKEM_N; i++) {
		u32 x = 0, y = 0;

		for (u32 j = 0; j < eta; j++) {
			u32 bx = 2 * i * eta + j, by = 2 * i * eta + eta + j;

			x += (in[bx / 8] >> (bx % 8)) & 1u;
			y += (in[by / 8] >> (by % 8)) & 1u;
		}
		f->c[i] = (u16)cond_sub_q(x + MLKEM_Q - y);
	}
}

void mlkem_prf(u8 *out, u32 eta, const u8 s[32], u8 b)
{
	struct sha3_ctx c;

	shake256_init(&c);
	sha3_absorb(&c, s, 32);
	sha3_absorb(&c, &b, 1);
	sha3_squeeze(&c, out, 64 * eta);
	sha3_wipe(&c);
}
