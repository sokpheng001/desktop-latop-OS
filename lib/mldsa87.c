/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * ML-DSA-87, written from NIST FIPS 204 (August 2024); algorithm and section numbers
 * refer to it. Built on the polynomial arithmetic, sampling and encoding in lib/mldsa.c
 * and SHA-3 in lib/sha3.c: H = SHAKE256 (3.7).
 *
 * The matrix A is sampled one entry at a time where it is used instead of being stored
 * (8 x 7 polynomials would be 56 KiB). Key generation needs about 12.8 KiB of stack on
 * x86_64 with its deepest call (measured with -fstack-usage), within a kernel thread's
 * 16 KiB. Secrets (rho', K, s1, s2, t0) are wiped before returning.
 */

#include "lib/mldsa.h"
#include "lib/mldsa87.h"
#include "lib/sha3.h"

#define K	  8
#define L	  7
#define ETA	  2
#define T1_BITS	  10			/* bitlen(q - 1) - d (7.2, pkEncode) */
#define ETA_BITS  3			/* bitlen(2 eta) (7.2, skEncode) */
#define T0_BOUND  (1u << (MLDSA_D - 1)) /* t0 in [-(2^(d-1) - 1), 2^(d-1)] */
#define T1_BYTES  (32 * T1_BITS)
#define ETA_BYTES (32 * ETA_BITS)
#define T0_BYTES  (32 * MLDSA_D)
#define TR_BYTES  64

/* Offsets of the parts of the private key (skEncode, Algorithm 24). */
#define SK_RHO 0
#define SK_KEY 32
#define SK_TR  64
#define SK_S1  (SK_TR + TR_BYTES)
#define SK_S2  (SK_S1 + L * ETA_BYTES)
#define SK_T0  (SK_S2 + K * ETA_BYTES)

_Static_assert(32 + K * T1_BYTES == MLDSA87_PK_BYTES, "public key size (table 2)");
_Static_assert(SK_T0 + K * T0_BYTES == MLDSA87_SK_BYTES, "private key size (table 2)");

static void wipe(void *p, usize n)
{
	volatile u8 *b = p;

	while (n--)
		*b++ = 0;
}

static void copy(u8 *to, const u8 *from, usize n)
{
	for (usize i = 0; i < n; i++)
		to[i] = from[i];
}

/* acc = sum over s of A[r][s] * v[s], all in NTT form, with A from ExpandA(rho)
 * (Algorithm 32) sampled entry by entry. */
static void row_times(struct mldsa_poly *acc, const u8 rho[32], u8 r, const struct mldsa_poly v[L])
{
	struct mldsa_poly a, t;

	for (u8 s = 0; s < L; s++) {
		mldsa_rej_ntt_poly(&a, rho, s, r);
		if (s == 0) {
			mldsa_multiply_ntt(acc, &a, &v[0]);
		} else {
			mldsa_multiply_ntt(&t, &a, &v[s]);
			mldsa_add(acc, acc, &t);
		}
	}
}

void mldsa87_keygen(u8 pk[MLDSA87_PK_BYTES], u8 sk[MLDSA87_SK_BYTES],
		    const u8 xi[MLDSA87_SEED_BYTES])
{
	struct sha3_ctx c;
	u8 seeds[128], kl[2] = {K, L};
	struct mldsa_poly s1_hat[L], s, t;

	/* (rho, rho', K) = H(xi || k || l, 128): k and l are appended for domain
	 * separation between the parameter sets. */
	shake256_init(&c);
	sha3_absorb(&c, xi, MLDSA87_SEED_BYTES);
	sha3_absorb(&c, kl, 2);
	sha3_squeeze(&c, seeds, sizeof(seeds));
	sha3_wipe(&c);
	const u8 *rho = seeds, *rho_prime = seeds + 32, *key = seeds + 96;

	copy(pk, rho, 32);
	copy(sk + SK_RHO, rho, 32);
	copy(sk + SK_KEY, key, 32);

	/* s1 (ExpandS, Algorithm 33: indices 0 to l - 1), stored and kept in NTT form */
	for (u16 r = 0; r < L; r++) {
		mldsa_rej_bounded_poly(&s1_hat[r], rho_prime, r, ETA);
		mldsa_bit_pack(sk + SK_S1 + r * ETA_BYTES, &s1_hat[r], ETA, ETA_BITS);
		mldsa_ntt(&s1_hat[r]);
	}

	/* t = NTT^-1(A * NTT(s1)) + s2, one row at a time; (t1, t0) = Power2Round(t) */
	for (u8 r = 0; r < K; r++) {
		row_times(&t, rho, r, s1_hat);
		mldsa_ntt_inverse(&t);
		/* s2 (ExpandS: indices l to l + k - 1) */
		mldsa_rej_bounded_poly(&s, rho_prime, (u16)(L + r), ETA);
		mldsa_bit_pack(sk + SK_S2 + r * ETA_BYTES, &s, ETA, ETA_BITS);
		mldsa_add(&t, &t, &s);
		for (u32 i = 0; i < MLDSA_N; i++) {
			u32 t1;
			s32 t0;

			mldsa_power2round(t.c[i], &t1, &t0);
			t.c[i] = t1;
			/* t0 mod q without a branch on the secret's sign */
			s.c[i] = (u32)t0 + (MLDSA_Q & (u32)(t0 >> 31));
		}
		mldsa_simple_bit_pack(pk + 32 + r * T1_BYTES, &t, T1_BITS);
		mldsa_bit_pack(sk + SK_T0 + r * T0_BYTES, &s, T0_BOUND, MLDSA_D);
	}

	/* tr = H(pk, 64) */
	shake256(sk + SK_TR, TR_BYTES, pk, MLDSA87_PK_BYTES);

	wipe(seeds, sizeof(seeds));
	wipe(s1_hat, sizeof(s1_hat));
	wipe(&s, sizeof(s));
	wipe(&t, sizeof(t));
}
