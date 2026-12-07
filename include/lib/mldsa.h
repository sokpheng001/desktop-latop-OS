/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-DSA (NIST FIPS 204) building blocks (lib/mldsa.c): arithmetic on polynomials of
 * 256 coefficients mod q = 8380417, the number-theoretic transform, and the rounding
 * functions (Power2Round, Decompose, hints). The signature scheme is built on these.
 */

#ifndef OS001_LIB_MLDSA_H
#define OS001_LIB_MLDSA_H

#include "types.h"

#ifndef __ASSEMBLY__

#define MLDSA_N 256
#define MLDSA_Q 8380417u /* 2^23 - 2^13 + 1 */
#define MLDSA_D 13	 /* bits dropped from t (FIPS 204, table 1) */

/* gamma2, the low-order rounding range: ML-DSA-87 (and -65) use (q - 1) / 32;
 * ML-DSA-44 uses (q - 1) / 88. */
#define MLDSA_GAMMA2_32 ((MLDSA_Q - 1) / 32)
#define MLDSA_GAMMA2_88 ((MLDSA_Q - 1) / 88)

/* A polynomial in Z_q[X]/(X^256 + 1), or its NTT; coefficients kept in [0, q). */
struct mldsa_poly {
	u32 c[MLDSA_N];
};

/* x mod q for any x < 2^46 (a product of two values below q), constant time. */
u32 mldsa_reduce(u64 x);

/* NTT and its inverse (FIPS 204, Algorithms 41 and 42), in place. */
void mldsa_ntt(struct mldsa_poly *w);
void mldsa_ntt_inverse(struct mldsa_poly *w);

/* c = a * b in NTT form (Algorithm 45), c = a + b, c = a - b. */
void mldsa_multiply_ntt(struct mldsa_poly *c, const struct mldsa_poly *a,
			const struct mldsa_poly *b);
void mldsa_add(struct mldsa_poly *c, const struct mldsa_poly *a, const struct mldsa_poly *b);
void mldsa_sub(struct mldsa_poly *c, const struct mldsa_poly *a, const struct mldsa_poly *b);

/* Power2Round (Algorithm 35): r = r1 * 2^13 + r0 mod q, r0 in (-2^12, 2^12]. */
void mldsa_power2round(u32 r, u32 *r1, s32 *r0);

/* Decompose (Algorithm 36) for gamma2 = MLDSA_GAMMA2_32 or _88: r = r1 * 2 gamma2 + r0
 * mod q, r0 in (-gamma2, gamma2] (or -gamma2 in the wrap-around case), constant time. */
void mldsa_decompose(u32 r, u32 gamma2, u32 *r1, s32 *r0);

/* HighBits and LowBits (Algorithms 37 and 38). */
u32 mldsa_high_bits(u32 r, u32 gamma2);
s32 mldsa_low_bits(u32 r, u32 gamma2);

/* MakeHint (Algorithm 39): 1 if adding z (mod q) to r changes its high bits. */
u32 mldsa_make_hint(u32 z, u32 r, u32 gamma2);

/* UseHint (Algorithm 40): the high bits of r corrected by the hint h (0 or 1). */
u32 mldsa_use_hint(u32 h, u32 r, u32 gamma2);

/* 1 if the infinity norm of w (coefficients taken mod+- q) is at least bound (1 <= bound
 * <= (q - 1) / 2), looking at every coefficient without a branch (2.3). */
u32 mldsa_norm_at_least(const struct mldsa_poly *w, u32 bound);

/*
 * Encoding (FIPS 204, 7.1). Coefficients are packed least significant bit first, bits
 * per coefficient.
 * SimpleBitPack / SimpleBitUnpack (Algorithms 16, 18): values in [0, 2^bits).
 * BitPack / BitUnpack (Algorithms 17, 19): values in [-a, b], stored as b - w in bits
 * bits; unpacking gives b - z mod q (not checked against the range: keys are trusted,
 * and signatures' z is checked by the verifier).
 */
void mldsa_simple_bit_pack(u8 *out, const struct mldsa_poly *w, u32 bits);
void mldsa_simple_bit_unpack(struct mldsa_poly *w, const u8 *in, u32 bits);
void mldsa_bit_pack(u8 *out, const struct mldsa_poly *w, u32 b, u32 bits);
void mldsa_bit_unpack(struct mldsa_poly *w, const u8 *in, u32 b, u32 bits);

/*
 * HintBitPack / HintBitUnpack (Algorithms 20, 21) for k polynomials of 0/1 hints with at
 * most omega ones in all: omega + k bytes. Unpacking returns -1 for a malformed
 * encoding (positions not increasing, counts out of range, padding not zero), which
 * makes a signature invalid.
 */
void mldsa_hint_pack(u8 *y, const struct mldsa_poly *h, u32 k, u32 omega);
int mldsa_hint_unpack(struct mldsa_poly *h, const u8 *y, u32 k, u32 omega);

/* The same in parts, to unpack one polynomial at a time: whether the encoding is well
 * formed, and polynomial i of an encoding already found well formed. */
bool mldsa_hint_valid(const u8 *y, u32 k, u32 omega);
void mldsa_hint_row(struct mldsa_poly *h, const u8 *y, u32 i, u32 omega);

/*
 * Sampling (7.3). RejNTTPoly (Algorithm 30) for ExpandA's entry A[r][s] from
 * SHAKE128(rho || s || r). RejBoundedPoly (Algorithm 31) for ExpandS from
 * SHAKE256(rho || index), index as two bytes, coefficients in [-eta, eta] (eta 2 or 4).
 * ExpandMask's polynomial (Algorithm 34) from SHAKE256(rho || index) for gamma1 = 2^17
 * or 2^19. SampleInBall (Algorithm 29): tau coefficients +-1 from SHAKE256(seed).
 */
void mldsa_rej_ntt_poly(struct mldsa_poly *a, const u8 rho[32], u8 s, u8 r);
void mldsa_rej_bounded_poly(struct mldsa_poly *a, const u8 rho[64], u16 index, u32 eta);
void mldsa_expand_mask_poly(struct mldsa_poly *y, const u8 rho[64], u16 index, u32 gamma1_bits);
void mldsa_sample_in_ball(struct mldsa_poly *c, const u8 *seed, usize seed_len, u32 tau);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_MLDSA_H */
