/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * ML-KEM-1024 key encapsulation (NIST FIPS 203, parameter set ML-KEM-1024: k = 4,
 * eta1 = eta2 = 2, du = 11, dv = 5; security category 5) (lib/mlkem1024.c). Two parties
 * agree on a 32-byte shared secret: one makes a key pair and publishes the encapsulation
 * key; the other encapsulates a fresh secret to it; the first decapsulates.
 *
 * The random inputs (d and z for key generation, m for encapsulation) must come from a
 * strong random source (the kernel's random_key_bytes); this library does not choose them.
 */

#ifndef OS001_LIB_MLKEM1024_H
#define OS001_LIB_MLKEM1024_H

#include "types.h"

#ifndef __ASSEMBLY__

#define MLKEM1024_EK_BYTES   1568 /* encapsulation key (public) */
#define MLKEM1024_DK_BYTES   3168 /* decapsulation key (secret) */
#define MLKEM1024_CT_BYTES   1568 /* ciphertext */
#define MLKEM1024_SS_BYTES   32	  /* shared secret */
#define MLKEM1024_SEED_BYTES 32	  /* each of d, z and m */

/* ML-KEM.KeyGen_internal (Algorithm 16) from the random seeds d and z. */
void mlkem1024_keygen(u8 ek[MLKEM1024_EK_BYTES], u8 dk[MLKEM1024_DK_BYTES],
		      const u8 d[MLKEM1024_SEED_BYTES], const u8 z[MLKEM1024_SEED_BYTES]);

/*
 * ML-KEM.Encaps (Algorithms 20 and 17) with the random message m. The encapsulation key
 * is checked first (7.2: every coefficient below q); returns -1 and writes nothing
 * useful if it fails, else 0.
 */
int mlkem1024_encaps(u8 ss[MLKEM1024_SS_BYTES], u8 ct[MLKEM1024_CT_BYTES],
		     const u8 ek[MLKEM1024_EK_BYTES], const u8 m[MLKEM1024_SEED_BYTES]);

/*
 * ML-KEM.Decaps (Algorithms 21 and 18). The decapsulation key is checked first (7.3:
 * the hash of the encapsulation key inside it must match); returns -1 if it fails, else
 * 0. A modified ciphertext is not an error: it yields an unrelated secret ("implicit
 * rejection"), chosen in constant time, so a forger learns nothing.
 */
int mlkem1024_decaps(u8 ss[MLKEM1024_SS_BYTES], const u8 dk[MLKEM1024_DK_BYTES],
		     const u8 ct[MLKEM1024_CT_BYTES]);

/* The input checks on their own (FIPS 203, 7.2 and 7.3). */
bool mlkem1024_ek_valid(const u8 ek[MLKEM1024_EK_BYTES]);
bool mlkem1024_dk_valid(const u8 dk[MLKEM1024_DK_BYTES]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_MLKEM1024_H */
