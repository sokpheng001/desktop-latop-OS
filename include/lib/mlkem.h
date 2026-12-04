/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-KEM (NIST FIPS 203) building blocks (lib/mlkem.c): arithmetic on polynomials of
 * 256 coefficients mod q = 3329, the number-theoretic transform, compression, byte
 * encoding and sampling. The key encapsulation itself is built on these.
 */

#ifndef OS001_LIB_MLKEM_H
#define OS001_LIB_MLKEM_H

#include "types.h"

#ifndef __ASSEMBLY__

#define MLKEM_N 256
#define MLKEM_Q 3329

/* A polynomial in Z_q[X]/(X^256 + 1), or its NTT representation; every coefficient is
 * kept in [0, q). */
struct mlkem_poly {
	u16 c[MLKEM_N];
};

/* x mod q for x < 2^24, without a division (constant time). */
u32 mlkem_reduce(u32 x);

/* NTT and its inverse (FIPS 203, Algorithms 9 and 10), in place. */
void mlkem_ntt(struct mlkem_poly *f);
void mlkem_ntt_inverse(struct mlkem_poly *f);

/* h = f * g for f, g in NTT representation (Algorithms 11 and 12). */
void mlkem_multiply_ntts(struct mlkem_poly *h, const struct mlkem_poly *f,
			 const struct mlkem_poly *g);

/* h = f + g and h = f - g, coefficient by coefficient. */
void mlkem_add(struct mlkem_poly *h, const struct mlkem_poly *f, const struct mlkem_poly *g);
void mlkem_sub(struct mlkem_poly *h, const struct mlkem_poly *f, const struct mlkem_poly *g);

/* Compress_d and Decompress_d (4.2.1, equations 4.7 and 4.8) for 1 <= d <= 11. */
u16 mlkem_compress(u16 x, u32 d);
u16 mlkem_decompress(u16 y, u32 d);

/* ByteEncode_d and ByteDecode_d (Algorithms 5 and 6) for 1 <= d <= 12: 32 * d bytes.
 * Decoding with d = 12 reduces every value mod q. */
void mlkem_byte_encode(u8 *out, const struct mlkem_poly *f, u32 d);
void mlkem_byte_decode(struct mlkem_poly *f, const u8 *in, u32 d);

/* SampleNTT (Algorithm 7): a uniform polynomial in NTT form from SHAKE128(rho || j || i). */
void mlkem_sample_ntt(struct mlkem_poly *a, const u8 rho[32], u8 j, u8 i);

/* SamplePolyCBD_eta (Algorithm 8) on 64 * eta bytes, for eta = 2 or 3. */
void mlkem_sample_cbd(struct mlkem_poly *f, const u8 *in, u32 eta);

/* PRF_eta (4.1, equation 4.3): SHAKE256(s || b), 64 * eta bytes. */
void mlkem_prf(u8 *out, u32 eta, const u8 s[32], u8 b);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_MLKEM_H */
