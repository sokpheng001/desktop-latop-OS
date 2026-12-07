/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * ML-DSA-87 digital signatures (NIST FIPS 204, parameter set ML-DSA-87: k = 8, l = 7,
 * eta = 2, tau = 60, gamma1 = 2^19, gamma2 = (q - 1) / 32, omega = 75; security
 * category 5) (lib/mldsa87.c): key generation, signing and verification.
 *
 * The random seed for key generation and the random value for signing must come from a
 * strong random source (the kernel's random_key_bytes); this library does not choose
 * them. Signing with a zero random value gives the deterministic variant (FIPS 204, 3.4),
 * which should only be used where no random source exists.
 */

#ifndef OS001_LIB_MLDSA87_H
#define OS001_LIB_MLDSA87_H

#include "types.h"

#ifndef __ASSEMBLY__

#define MLDSA87_PK_BYTES   2592 /* public key: rho and t1 (32 + 8 * 320) */
#define MLDSA87_SK_BYTES   4896 /* private key: rho, K, tr, s1, s2, t0 */
#define MLDSA87_SEED_BYTES 32	/* the key generation seed xi */
#define MLDSA87_SIG_BYTES  4627 /* signature: c~, z and the hints (64 + 7 * 640 + 83) */
#define MLDSA87_RND_BYTES  32	/* the signing random value rnd */
#define MLDSA87_CTX_MAX	   255	/* longest context string */

/* ML-DSA.KeyGen_internal (Algorithm 6) from the random seed xi. */
void mldsa87_keygen(u8 pk[MLDSA87_PK_BYTES], u8 sk[MLDSA87_SK_BYTES],
		    const u8 xi[MLDSA87_SEED_BYTES]);

/*
 * ML-DSA.Sign (Algorithm 2): signs msg with the context string ctx (at most 255 bytes,
 * may be empty; it separates uses of one key, e.g. "OS-001 kernel"). Returns -1 if ctx
 * is too long or (with negligible probability) no signature was found within the
 * iteration limit, else 0.
 */
int mldsa87_sign(u8 sig[MLDSA87_SIG_BYTES], const u8 sk[MLDSA87_SK_BYTES], const u8 *msg,
		 usize msg_len, const u8 *ctx, usize ctx_len, const u8 rnd[MLDSA87_RND_BYTES]);

/* ML-DSA.Sign_internal (Algorithm 7) on an already formatted message M'. */
int mldsa87_sign_internal(u8 sig[MLDSA87_SIG_BYTES], const u8 sk[MLDSA87_SK_BYTES],
			  const u8 *m_prime, usize m_len, const u8 rnd[MLDSA87_RND_BYTES]);

/*
 * ML-DSA.Verify (Algorithm 3): true only if sig is a valid signature of msg with the
 * context string ctx under pk. Every part of the signature is untrusted input: a wrong
 * length context, a malformed hint encoding or z out of range makes it invalid.
 */
bool mldsa87_verify(const u8 pk[MLDSA87_PK_BYTES], const u8 *msg, usize msg_len, const u8 *ctx,
		    usize ctx_len, const u8 sig[MLDSA87_SIG_BYTES]);

/* ML-DSA.Verify_internal (Algorithm 8) on an already formatted message M'. */
bool mldsa87_verify_internal(const u8 pk[MLDSA87_PK_BYTES], const u8 *m_prime, usize m_len,
			     const u8 sig[MLDSA87_SIG_BYTES]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_MLDSA87_H */
