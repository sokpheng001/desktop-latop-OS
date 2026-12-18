/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-KEM-1024, written from NIST FIPS 203 (August 2024); algorithm and section numbers
 * refer to it. Built on the polynomial arithmetic in lib/mlkem.c and SHA-3 in lib/sha3.c:
 * G = SHA3-512, H = SHA3-256, J = SHAKE256 to 32 bytes (4.1).
 *
 * The matrix A is sampled one entry at a time where it is used instead of being stored.
 * The deepest call, decapsulation (which re-encrypts), needs about 9.5 KiB of stack on
 * x86_64 (measured with -fstack-usage), within a kernel thread's 16 KiB. Secrets (s, e,
 * y, the message, the derived keys) are wiped before returning. Decapsulation compares
 * the ciphertexts and picks the real or the rejection secret without a branch.
 */

#include "lib/mlkem.h"
#include "lib/mlkem1024.h"
#include "lib/sha3.h"

#define K	  4
#define ETA	  2 /* eta1 = eta2 for ML-KEM-1024 */
#define DU	  11
#define DV	  5
#define POLY_12	  384		     /* ByteEncode_12 of one polynomial: 32 * 12 bytes */
#define PKE_DK	  (K * POLY_12)	     /* K-PKE decryption key */
#define PKE_EK	  (K * POLY_12 + 32) /* K-PKE encryption key = ek */
#define C1_BYTES  (32 * DU * K)	     /* the compressed u */
#define PRF_BYTES (64 * ETA)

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

/* A polynomial sampled from the centered binomial distribution with PRF(seed, n). */
static void sample_noise(struct mlkem_poly *f, const u8 seed[32], u8 n)
{
	u8 buf[PRF_BYTES];

	mlkem_prf(buf, ETA, seed, n);
	mlkem_sample_cbd(f, buf, ETA);
	wipe(buf, sizeof(buf));
}

/* acc += a * b, all in NTT form. */
static void mul_add(struct mlkem_poly *acc, const struct mlkem_poly *a, const struct mlkem_poly *b)
{
	struct mlkem_poly t;

	mlkem_multiply_ntts(&t, a, b);
	mlkem_add(acc, acc, &t);
}

/* K-PKE.KeyGen (Algorithm 13): ek_pke and dk_pke from the seed d. */
static void pke_keygen(u8 ek[PKE_EK], u8 dk[PKE_DK], const u8 d[32])
{
	u8 g_in[33], rho_sigma[64];
	struct mlkem_poly s[K], e, t, a;

	/* (rho, sigma) = G(d || k): k is appended for domain separation. */
	copy(g_in, d, 32);
	g_in[32] = K;
	sha3_512(rho_sigma, g_in, sizeof(g_in));
	const u8 *rho = rho_sigma, *sigma = rho_sigma + 32;

	for (u8 i = 0; i < K; i++) {
		sample_noise(&s[i], sigma, i);
		mlkem_ntt(&s[i]);
	}
	for (u8 i = 0; i < K; i++) {
		/* t[i] = sum_j A[i][j] * s[j] + e[i], with A[i][j] = SampleNTT(rho || j || i). */
		sample_noise(&e, sigma, (u8)(K + i));
		mlkem_ntt(&e);
		t = e;
		for (u8 j = 0; j < K; j++) {
			mlkem_sample_ntt(&a, rho, j, i);
			mul_add(&t, &a, &s[j]);
		}
		mlkem_byte_encode(ek + i * POLY_12, &t, 12);
		mlkem_byte_encode(dk + i * POLY_12, &s[i], 12);
	}
	copy(ek + K * POLY_12, rho, 32);
	wipe(s, sizeof(s));
	wipe(&e, sizeof(e));
	wipe(g_in, sizeof(g_in));
	wipe(rho_sigma, sizeof(rho_sigma));
}

/* K-PKE.Encrypt (Algorithm 14): c from ek, the message m and the randomness r. */
static void pke_encrypt(u8 c[MLKEM1024_CT_BYTES], const u8 ek[PKE_EK], const u8 m[32],
			const u8 r[32])
{
	const u8 *rho = ek + K * POLY_12;
	struct mlkem_poly y[K], u, v, a, t;

	for (u8 i = 0; i < K; i++) {
		sample_noise(&y[i], r, i);
		mlkem_ntt(&y[i]);
	}
	/* u[i] = NTT^-1(sum_j A[j][i] * y[j]) + e1[i], with e1[i] from PRF(r, k + i). */
	for (u8 i = 0; i < K; i++) {
		for (u32 n = 0; n < MLKEM_N; n++)
			u.c[n] = 0;
		for (u8 j = 0; j < K; j++) {
			mlkem_sample_ntt(&a, rho, i, j);
			mul_add(&u, &a, &y[j]);
		}
		mlkem_ntt_inverse(&u);
		sample_noise(&t, r, (u8)(K + i));
		mlkem_add(&u, &u, &t);
		for (u32 n = 0; n < MLKEM_N; n++)
			u.c[n] = mlkem_compress(u.c[n], DU);
		mlkem_byte_encode(c + i * 32 * DU, &u, DU);
	}
	/* v = NTT^-1(t^T * y) + e2 + Decompress_1(m), e2 from PRF(r, 2k). */
	for (u32 n = 0; n < MLKEM_N; n++)
		v.c[n] = 0;
	for (u8 j = 0; j < K; j++) {
		mlkem_byte_decode(&t, ek + j * POLY_12, 12);
		mul_add(&v, &t, &y[j]);
	}
	mlkem_ntt_inverse(&v);
	sample_noise(&t, r, 2 * K);
	mlkem_add(&v, &v, &t);
	mlkem_byte_decode(&t, m, 1);
	for (u32 n = 0; n < MLKEM_N; n++)
		t.c[n] = mlkem_decompress(t.c[n], 1);
	mlkem_add(&v, &v, &t);
	for (u32 n = 0; n < MLKEM_N; n++)
		v.c[n] = mlkem_compress(v.c[n], DV);
	mlkem_byte_encode(c + C1_BYTES, &v, DV);
	wipe(y, sizeof(y));
	wipe(&u, sizeof(u));
	wipe(&v, sizeof(v));
	wipe(&t, sizeof(t));
}

/* K-PKE.Decrypt (Algorithm 15): the message m from dk_pke and c. */
static void pke_decrypt(u8 m[32], const u8 dk[PKE_DK], const u8 c[MLKEM1024_CT_BYTES])
{
	struct mlkem_poly w, u, s, v;

	/* w = v' - NTT^-1(s^T * NTT(u')) */
	for (u32 n = 0; n < MLKEM_N; n++)
		w.c[n] = 0;
	for (u8 i = 0; i < K; i++) {
		mlkem_byte_decode(&u, c + i * 32 * DU, DU);
		for (u32 n = 0; n < MLKEM_N; n++)
			u.c[n] = mlkem_decompress(u.c[n], DU);
		mlkem_ntt(&u);
		mlkem_byte_decode(&s, dk + i * POLY_12, 12);
		mul_add(&w, &s, &u);
	}
	mlkem_ntt_inverse(&w);
	mlkem_byte_decode(&v, c + C1_BYTES, DV);
	for (u32 n = 0; n < MLKEM_N; n++)
		v.c[n] = mlkem_decompress(v.c[n], DV);
	mlkem_sub(&w, &v, &w);
	for (u32 n = 0; n < MLKEM_N; n++)
		w.c[n] = mlkem_compress(w.c[n], 1);
	mlkem_byte_encode(m, &w, 1);
	wipe(&w, sizeof(w));
	wipe(&s, sizeof(s));
}

void mlkem1024_keygen(u8 ek[MLKEM1024_EK_BYTES], u8 dk[MLKEM1024_DK_BYTES],
		      const u8 d[MLKEM1024_SEED_BYTES], const u8 z[MLKEM1024_SEED_BYTES])
{
	/* dk = dk_pke || ek || H(ek) || z (Algorithm 16) */
	pke_keygen(ek, dk, d);
	copy(dk + PKE_DK, ek, PKE_EK);
	sha3_256(dk + PKE_DK + PKE_EK, ek, PKE_EK);
	copy(dk + PKE_DK + PKE_EK + 32, z, 32);
}

bool mlkem1024_ek_valid(const u8 ek[MLKEM1024_EK_BYTES])
{
	/* Modulus check (7.2): ByteEncode_12(ByteDecode_12(ek)) == ek, i.e. no coefficient
	 * of t is q or more. Public data: no need for constant time. */
	struct mlkem_poly t;
	u8 again[POLY_12];

	for (u32 i = 0; i < K; i++) {
		mlkem_byte_decode(&t, ek + i * POLY_12, 12);
		mlkem_byte_encode(again, &t, 12);
		for (u32 b = 0; b < POLY_12; b++)
			if (again[b] != ek[i * POLY_12 + b])
				return false;
	}
	return true;
}

bool mlkem1024_dk_valid(const u8 dk[MLKEM1024_DK_BYTES])
{
	/* Hash check (7.3): H(ek inside dk) == the hash stored after it. */
	u8 h[32];
	u8 diff = 0;

	sha3_256(h, dk + PKE_DK, PKE_EK);
	for (u32 b = 0; b < 32; b++)
		diff |= h[b] ^ dk[PKE_DK + PKE_EK + b];
	return diff == 0;
}

int mlkem1024_encaps(u8 ss[MLKEM1024_SS_BYTES], u8 ct[MLKEM1024_CT_BYTES],
		     const u8 ek[MLKEM1024_EK_BYTES], const u8 m[MLKEM1024_SEED_BYTES])
{
	u8 g_in[64], kr[64];

	if (!mlkem1024_ek_valid(ek))
		return -1;
	/* (K, r) = G(m || H(ek)) (Algorithm 17) */
	copy(g_in, m, 32);
	sha3_256(g_in + 32, ek, MLKEM1024_EK_BYTES);
	sha3_512(kr, g_in, sizeof(g_in));
	pke_encrypt(ct, ek, m, kr + 32);
	copy(ss, kr, 32);
	wipe(g_in, sizeof(g_in));
	wipe(kr, sizeof(kr));
	return 0;
}

int mlkem1024_decaps(u8 ss[MLKEM1024_SS_BYTES], const u8 dk[MLKEM1024_DK_BYTES],
		     const u8 ct[MLKEM1024_CT_BYTES])
{
	const u8 *ek = dk + PKE_DK, *h = dk + PKE_DK + PKE_EK, *z = h + 32;
	u8 g_in[64], kr[64], reject[32], again[MLKEM1024_CT_BYTES];
	struct sha3_ctx c;
	u8 diff = 0;

	if (!mlkem1024_dk_valid(dk))
		return -1;
	/* m' = Decrypt(dk_pke, c); (K', r') = G(m' || h); K-bar = J(z || c) (Algorithm 18) */
	pke_decrypt(g_in, dk, ct);
	copy(g_in + 32, h, 32);
	sha3_512(kr, g_in, sizeof(g_in));
	shake256_init(&c);
	sha3_absorb(&c, z, 32);
	sha3_absorb(&c, ct, MLKEM1024_CT_BYTES);
	sha3_squeeze(&c, reject, 32);
	sha3_wipe(&c);

	/* Re-encrypt and compare; keep K' only if c' == c, without a branch on the result. */
	pke_encrypt(again, ek, g_in, kr + 32);
	for (u32 b = 0; b < MLKEM1024_CT_BYTES; b++)
		diff |= again[b] ^ ct[b];
	/* mask = 0xff if the ciphertexts differ, 0 if they are equal */
	u8 mask = (u8)(0u - (((u32)diff + 0xffu) >> 8));

	for (u32 b = 0; b < 32; b++)
		ss[b] = (u8)((kr[b] & ~mask) | (reject[b] & mask));
	wipe(g_in, sizeof(g_in));
	wipe(kr, sizeof(kr));
	wipe(reject, sizeof(reject));
	wipe(again, sizeof(again));
	return 0;
}
