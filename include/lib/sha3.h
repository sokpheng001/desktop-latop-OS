/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * SHA-3 hash functions and SHAKE extendable-output functions (FIPS 202) (lib/sha3.c):
 * the base of the post-quantum algorithms OS-001 uses (ML-KEM, ML-DSA, SLH-DSA;
 * docs/SECURITY.md §7).
 */

#ifndef OS001_LIB_SHA3_H
#define OS001_LIB_SHA3_H

#include "types.h"

#ifndef __ASSEMBLY__

#define SHA3_256_BYTES 32
#define SHA3_512_BYTES 64

/* Sponge state: 25 64-bit lanes (1600 bits), the rate in bytes, the position in the
 * current block, and the domain bits that pad the message. */
struct sha3_ctx {
	u64 lanes[25];
	u32 rate;
	u32 pos;
	u8 domain;
	bool squeezing;
};

/* Start a hash or XOF. */
void sha3_256_init(struct sha3_ctx *c);
void sha3_512_init(struct sha3_ctx *c);
void shake128_init(struct sha3_ctx *c);
void shake256_init(struct sha3_ctx *c);

/* Add len bytes of message. Only before the first squeeze. */
void sha3_absorb(struct sha3_ctx *c, const void *data, usize len);

/* Produce len bytes of output; may be called repeatedly (SHAKE). For SHA3-256 and
 * SHA3-512, squeeze exactly the digest size once. */
void sha3_squeeze(struct sha3_ctx *c, void *out, usize len);

/* Overwrite the state, so nothing about the message stays in memory. */
void sha3_wipe(struct sha3_ctx *c);

/* One-call forms. */
void sha3_256(u8 out[SHA3_256_BYTES], const void *data, usize len);
void sha3_512(u8 out[SHA3_512_BYTES], const void *data, usize len);
void shake128(void *out, usize out_len, const void *data, usize len);
void shake256(void *out, usize out_len, const void *data, usize len);

/* The Keccak-p[1600, 24] permutation on 25 lanes (FIPS 202, 3.3 and 3.4). */
void keccak_f1600(u64 lanes[25]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_SHA3_H */
