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
 * (8 x 7 polynomials would be 56 KiB). Measured with -fstack-usage on x86_64 and AArch64,
 * with the deepest calls: key generation needs about 11.5 KiB of stack, signing about
 * 14 KiB, within a kernel thread's 16 KiB (the kernel's crypto service should give the
 * thread that signs more room). Secrets (rho', K, s1, s2, t0, y) are wiped before
 * returning.
 *
 * Signing keeps only NTT(y) and NTT(c) across a try, and decodes s1, s2 and t0 from the
 * private key where they are needed; w is computed twice (once for c~, once for the
 * checks and hints) instead of being stored. The rejection checks look at every
 * coefficient and decide once per try, so their timing does not show which coefficient
 * failed; tries that are rejected reveal nothing, as FIPS 204 intends (3.6.3).
 *
 * Verification works on public data only. It checks the signature's encoding first
 * (hints, z), then recomputes w1' row by row with only NTT(z) stored; it needs about
 * 14 KiB of stack, like signing.
 */

#include "lib/mldsa.h"
#include "lib/mldsa87.h"
#include "lib/sha3.h"

#define K	    8
#define L	    7
#define ETA	    2
#define T1_BITS	    10			  /* bitlen(q - 1) - d (7.2, pkEncode) */
#define ETA_BITS    3			  /* bitlen(2 eta) (7.2, skEncode) */
#define T0_BOUND    (1u << (MLDSA_D - 1)) /* t0 in [-(2^(d-1) - 1), 2^(d-1)] */
#define T1_BYTES    (32 * T1_BITS)
#define ETA_BYTES   (32 * ETA_BITS)
#define T0_BYTES    (32 * MLDSA_D)
#define TR_BYTES    64
#define TAU	    60
#define BETA	    (TAU * ETA) /* 120 */
#define GAMMA1_BITS 19		/* gamma1 = 2^19 */
#define GAMMA1	    (1u << GAMMA1_BITS)
#define GAMMA2	    MLDSA_GAMMA2_32 /* (q - 1) / 32 */
#define OMEGA	    75
#define CT_BYTES    64 /* c~: lambda / 4 with lambda = 256 */
#define W1_BITS	    4  /* bitlen((q - 1) / (2 gamma2) - 1) (7.2, w1Encode) */
#define Z_BITS	    (1 + GAMMA1_BITS)
#define Z_BYTES	    (32 * Z_BITS)
#define SIG_Z	    CT_BYTES
#define SIG_H	    (SIG_Z + L * Z_BYTES)
#define MU_BYTES    64
#define KAPPA_MAX   (0xffffu - L) /* the mask index must fit in two bytes */

/* Offsets of the parts of the private key (skEncode, Algorithm 24). */
#define SK_RHO 0
#define SK_KEY 32
#define SK_TR  64
#define SK_S1  (SK_TR + TR_BYTES)
#define SK_S2  (SK_S1 + L * ETA_BYTES)
#define SK_T0  (SK_S2 + K * ETA_BYTES)

_Static_assert(32 + K * T1_BYTES == MLDSA87_PK_BYTES, "public key size (table 2)");
_Static_assert(SK_T0 + K * T0_BYTES == MLDSA87_SK_BYTES, "private key size (table 2)");
_Static_assert(SIG_H + OMEGA + K == MLDSA87_SIG_BYTES, "signature size (table 2)");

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
 * (Algorithm 32) sampled entry by entry into the caller's scratch polynomial a (the
 * products are taken coefficient by coefficient, so a can hold its own product). */
static void row_times(struct mldsa_poly *acc, struct mldsa_poly *a, const u8 rho[32], u8 r,
		      const struct mldsa_poly v[L])
{
	for (u8 s = 0; s < L; s++) {
		mldsa_rej_ntt_poly(a, rho, s, r);
		mldsa_multiply_ntt(s == 0 ? acc : a, a, &v[s]);
		if (s != 0)
			mldsa_add(acc, acc, a);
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
		row_times(&t, &s, rho, r, s1_hat);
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

/* x mod q for a signed x in (-q, q), without a branch on its sign. */
static u32 from_signed(s32 x)
{
	return (u32)x + (MLDSA_Q & (u32)(x >> 31));
}

/* 1 if the infinity norm of w (coefficients taken mod+- q) is at least bound, looking at
 * every coefficient without a branch. */
static u32 norm_at_least(const struct mldsa_poly *w, u32 bound)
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

/* t = NTT^-1(c_hat * NTT(v)); v is transformed in place. */
static void times_c(struct mldsa_poly *t, const struct mldsa_poly *c_hat, struct mldsa_poly *v)
{
	mldsa_ntt(v);
	mldsa_multiply_ntt(t, c_hat, v);
	mldsa_ntt_inverse(t);
}

/* Sign_internal (Algorithm 7) from mu = H(tr || M', 64). */
static int sign_mu(u8 sig[MLDSA87_SIG_BYTES], const u8 sk[MLDSA87_SK_BYTES], const u8 mu[MU_BYTES],
		   const u8 rnd[MLDSA87_RND_BYTES])
{
	struct sha3_ctx c;
	u8 rho_pp[64], w1_bytes[32 * W1_BITS];
	struct mldsa_poly y_hat[L], c_hat, w, a, t;
	const u8 *rho = sk + SK_RHO;
	int result = -1;

	/* rho'' = H(K || rnd || mu, 64) */
	shake256_init(&c);
	sha3_absorb(&c, sk + SK_KEY, 32);
	sha3_absorb(&c, rnd, MLDSA87_RND_BYTES);
	sha3_absorb(&c, mu, MU_BYTES);
	sha3_squeeze(&c, rho_pp, sizeof(rho_pp));

	for (u32 kappa = 0; kappa <= KAPPA_MAX; kappa += L) {
		u32 reject = 0, hints = 0;

		/* y = ExpandMask(rho'', kappa) (Algorithm 34), kept in NTT form */
		for (u32 s = 0; s < L; s++) {
			mldsa_expand_mask_poly(&y_hat[s], rho_pp, (u16)(kappa + s), GAMMA1_BITS);
			mldsa_ntt(&y_hat[s]);
		}

		/* c~ = H(mu || w1Encode(w1), 64) with w = NTT^-1(A * NTT(y)), row by row */
		shake256_init(&c);
		sha3_absorb(&c, mu, MU_BYTES);
		for (u8 r = 0; r < K; r++) {
			row_times(&w, &a, rho, r, y_hat);
			mldsa_ntt_inverse(&w);
			for (u32 i = 0; i < MLDSA_N; i++)
				t.c[i] = mldsa_high_bits(w.c[i], GAMMA2);
			mldsa_simple_bit_pack(w1_bytes, &t, W1_BITS);
			sha3_absorb(&c, w1_bytes, sizeof(w1_bytes));
		}
		sha3_squeeze(&c, sig, CT_BYTES);
		mldsa_sample_in_ball(&c_hat, sig, CT_BYTES, TAU);
		mldsa_ntt(&c_hat);

		/* z = y + <<c s1>>: checked against gamma1 - beta, packed into sig */
		for (u32 s = 0; s < L; s++) {
			mldsa_bit_unpack(&a, sk + SK_S1 + s * ETA_BYTES, ETA, ETA_BITS);
			times_c(&t, &c_hat, &a);
			a = y_hat[s];
			mldsa_ntt_inverse(&a);
			mldsa_add(&t, &a, &t);
			reject |= norm_at_least(&t, GAMMA1 - BETA);
			mldsa_bit_pack(sig + SIG_Z + s * Z_BYTES, &t, GAMMA1, Z_BITS);
		}

		/* Row by row: r0 = LowBits(w - <<c s2>>), <<c t0>> and the hints, packed as
		 * HintBitPack (Algorithm 20) */
		for (u32 i = 0; i < OMEGA + K; i++)
			sig[SIG_H + i] = 0;
		for (u8 r = 0; r < K; r++) {
			row_times(&w, &a, rho, r, y_hat);
			mldsa_ntt_inverse(&w);
			mldsa_bit_unpack(&a, sk + SK_S2 + r * ETA_BYTES, ETA, ETA_BITS);
			times_c(&t, &c_hat, &a);
			mldsa_sub(&w, &w, &t); /* w - cs2 */
			for (u32 i = 0; i < MLDSA_N; i++)
				a.c[i] = from_signed(mldsa_low_bits(w.c[i], GAMMA2));
			reject |= norm_at_least(&a, GAMMA2 - BETA);

			mldsa_bit_unpack(&a, sk + SK_T0 + r * T0_BYTES, T0_BOUND, MLDSA_D);
			times_c(&t, &c_hat, &a); /* ct0 */
			reject |= norm_at_least(&t, GAMMA2);
			mldsa_add(&w, &w, &t); /* w - cs2 + ct0 */
			/* h = MakeHint(-ct0, w - cs2 + ct0); the hints become part of the
			 * signature, so their positions are not secret */
			for (u32 i = 0; i < MLDSA_N; i++) {
				if (mldsa_make_hint(mldsa_reduce(MLDSA_Q - t.c[i]), w.c[i],
						    GAMMA2)) {
					if (hints < OMEGA)
						sig[SIG_H + hints] = (u8)i;
					hints++;
				}
			}
			sig[SIG_H + OMEGA + r] = (u8)(hints < OMEGA ? hints : OMEGA);
		}
		if (!reject && hints <= OMEGA) {
			result = 0;
			break;
		}
	}

	sha3_wipe(&c);
	wipe(rho_pp, sizeof(rho_pp));
	wipe(y_hat, sizeof(y_hat));
	wipe(&w, sizeof(w));
	wipe(&a, sizeof(a));
	wipe(&t, sizeof(t));
	if (result != 0)
		wipe(sig, MLDSA87_SIG_BYTES);
	return result;
}

int mldsa87_sign_internal(u8 sig[MLDSA87_SIG_BYTES], const u8 sk[MLDSA87_SK_BYTES],
			  const u8 *m_prime, usize m_len, const u8 rnd[MLDSA87_RND_BYTES])
{
	struct sha3_ctx c;
	u8 mu[MU_BYTES];

	/* mu = H(tr || M', 64) */
	shake256_init(&c);
	sha3_absorb(&c, sk + SK_TR, TR_BYTES);
	sha3_absorb(&c, m_prime, m_len);
	sha3_squeeze(&c, mu, MU_BYTES);
	sha3_wipe(&c);
	return sign_mu(sig, sk, mu, rnd);
}

int mldsa87_sign(u8 sig[MLDSA87_SIG_BYTES], const u8 sk[MLDSA87_SK_BYTES], const u8 *msg,
		 usize msg_len, const u8 *ctx, usize ctx_len, const u8 rnd[MLDSA87_RND_BYTES])
{
	struct sha3_ctx c;
	u8 mu[MU_BYTES], prefix[2] = {0, (u8)ctx_len};

	if (ctx_len > MLDSA87_CTX_MAX)
		return -1;
	/* M' = 0 || |ctx| || ctx || M (Algorithm 2, pure signing), hashed without a copy */
	shake256_init(&c);
	sha3_absorb(&c, sk + SK_TR, TR_BYTES);
	sha3_absorb(&c, prefix, 2);
	sha3_absorb(&c, ctx, ctx_len);
	sha3_absorb(&c, msg, msg_len);
	sha3_squeeze(&c, mu, MU_BYTES);
	sha3_wipe(&c);
	return sign_mu(sig, sk, mu, rnd);
}

/* Verify_internal (Algorithm 8) from mu = H(H(pk, 64) || M', 64). */
static bool verify_mu(const u8 pk[MLDSA87_PK_BYTES], const u8 mu[MU_BYTES],
		      const u8 sig[MLDSA87_SIG_BYTES])
{
	struct sha3_ctx c;
	u8 w1_bytes[32 * W1_BITS], c_tilde[CT_BYTES];
	struct mldsa_poly z_hat[L], c_hat, w, a, h;
	const u8 *rho = pk;
	u32 bad = 0;

	/* sigDecode (Algorithm 27): a malformed hint encoding is an invalid signature */
	if (!mldsa_hint_valid(sig + SIG_H, K, OMEGA))
		return false;
	for (u32 s = 0; s < L; s++) {
		mldsa_bit_unpack(&z_hat[s], sig + SIG_Z + s * Z_BYTES, GAMMA1, Z_BITS);
		bad |= norm_at_least(&z_hat[s], GAMMA1 - BETA);
		mldsa_ntt(&z_hat[s]);
	}
	if (bad)
		return false;

	mldsa_sample_in_ball(&c_hat, sig, CT_BYTES, TAU);
	mldsa_ntt(&c_hat);

	/* w'_Approx = NTT^-1(A * NTT(z) - NTT(c) * NTT(t1 * 2^d)), w1' = UseHint(h, w'_Approx),
	 * c~' = H(mu || w1Encode(w1'), 64), row by row */
	shake256_init(&c);
	sha3_absorb(&c, mu, MU_BYTES);
	for (u8 r = 0; r < K; r++) {
		row_times(&w, &a, rho, r, z_hat);
		mldsa_simple_bit_unpack(&a, pk + 32 + r * T1_BYTES, T1_BITS);
		for (u32 i = 0; i < MLDSA_N; i++)
			a.c[i] <<= MLDSA_D; /* t1 * 2^d < 2^23 < q */
		mldsa_ntt(&a);
		mldsa_multiply_ntt(&a, &a, &c_hat);
		mldsa_sub(&w, &w, &a);
		mldsa_ntt_inverse(&w);
		mldsa_hint_row(&h, sig + SIG_H, r, OMEGA);
		for (u32 i = 0; i < MLDSA_N; i++)
			a.c[i] = mldsa_use_hint(h.c[i], w.c[i], GAMMA2);
		mldsa_simple_bit_pack(w1_bytes, &a, W1_BITS);
		sha3_absorb(&c, w1_bytes, sizeof(w1_bytes));
	}
	sha3_squeeze(&c, c_tilde, CT_BYTES);
	sha3_wipe(&c);

	for (u32 i = 0; i < CT_BYTES; i++)
		bad |= c_tilde[i] ^ sig[i];
	return bad == 0;
}

/* mu = H(tr || pieces..., 64) with tr = H(pk, 64) */
static void verify_message_hash(u8 mu[MU_BYTES], const u8 pk[MLDSA87_PK_BYTES], const u8 *prefix,
				usize prefix_len, const u8 *ctx, usize ctx_len, const u8 *msg,
				usize msg_len)
{
	struct sha3_ctx c;
	u8 tr[TR_BYTES];

	shake256(tr, TR_BYTES, pk, MLDSA87_PK_BYTES);
	shake256_init(&c);
	sha3_absorb(&c, tr, TR_BYTES);
	sha3_absorb(&c, prefix, prefix_len);
	sha3_absorb(&c, ctx, ctx_len);
	sha3_absorb(&c, msg, msg_len);
	sha3_squeeze(&c, mu, MU_BYTES);
	sha3_wipe(&c);
}

bool mldsa87_verify_internal(const u8 pk[MLDSA87_PK_BYTES], const u8 *m_prime, usize m_len,
			     const u8 sig[MLDSA87_SIG_BYTES])
{
	u8 mu[MU_BYTES];

	verify_message_hash(mu, pk, NULL, 0, NULL, 0, m_prime, m_len);
	return verify_mu(pk, mu, sig);
}

bool mldsa87_verify(const u8 pk[MLDSA87_PK_BYTES], const u8 *msg, usize msg_len, const u8 *ctx,
		    usize ctx_len, const u8 sig[MLDSA87_SIG_BYTES])
{
	u8 mu[MU_BYTES], prefix[2] = {0, (u8)ctx_len};

	if (ctx_len > MLDSA87_CTX_MAX)
		return false;
	/* M' = 0 || |ctx| || ctx || M (Algorithm 3, pure verification) */
	verify_message_hash(mu, pk, prefix, 2, ctx, ctx_len, msg, msg_len);
	return verify_mu(pk, mu, sig);
}
