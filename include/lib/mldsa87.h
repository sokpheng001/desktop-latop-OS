/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * ML-DSA-87 digital signatures (NIST FIPS 204, parameter set ML-DSA-87: k = 8, l = 7,
 * eta = 2, tau = 60, gamma1 = 2^19, gamma2 = (q - 1) / 32, omega = 75; security
 * category 5) (lib/mldsa87.c). Signing and verification follow in later steps.
 *
 * The random seed for key generation must come from a strong random source (the
 * kernel's random_key_bytes); this library does not choose it.
 */

#ifndef OS001_LIB_MLDSA87_H
#define OS001_LIB_MLDSA87_H

#include "types.h"

#ifndef __ASSEMBLY__

#define MLDSA87_PK_BYTES   2592 /* public key: rho and t1 (32 + 8 * 320) */
#define MLDSA87_SK_BYTES   4896 /* private key: rho, K, tr, s1, s2, t0 */
#define MLDSA87_SEED_BYTES 32	/* the key generation seed xi */

/* ML-DSA.KeyGen_internal (Algorithm 6) from the random seed xi. */
void mldsa87_keygen(u8 pk[MLDSA87_PK_BYTES], u8 sk[MLDSA87_SK_BYTES],
		    const u8 xi[MLDSA87_SEED_BYTES]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_MLDSA87_H */
