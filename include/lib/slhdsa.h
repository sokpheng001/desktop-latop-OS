/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * SLH-DSA (NIST FIPS 205) building blocks (lib/slhdsa.c) for the parameter set
 * SLH-DSA-SHAKE-256s, the boot chain's signature: addresses (section 4.2), the SHAKE hash
 * functions (section 11.1) and the WOTS+ one-time signature (section 5). The hypertree,
 * FORS and the signature scheme are built on these.
 */

#ifndef OS001_LIB_SLHDSA_H
#define OS001_LIB_SLHDSA_H

#include "types.h"

#ifndef __ASSEMBLY__

/* SLH-DSA-SHAKE-256s (FIPS 205, table 2). */
#define SLHDSA_N	  32 /* security parameter: bytes per hash value */
#define SLHDSA_LG_W	  4  /* bits per WOTS+ digit */
#define SLHDSA_W	  16 /* 2^lg_w */
#define SLHDSA_LEN1	  64 /* 8n / lg_w message digits */
#define SLHDSA_LEN2	  3  /* checksum digits: floor(log2(len1 (w - 1)) / lg_w) + 1 */
#define SLHDSA_LEN	  (SLHDSA_LEN1 + SLHDSA_LEN2) /* WOTS+ chains */
#define SLHDSA_ADRS_BYTES 32

/* Address types (FIPS 205, section 4.2). */
#define SLHDSA_WOTS_HASH  0
#define SLHDSA_WOTS_PK	  1
#define SLHDSA_TREE	  2
#define SLHDSA_FORS_TREE  3
#define SLHDSA_FORS_ROOTS 4
#define SLHDSA_WOTS_PRF	  5
#define SLHDSA_FORS_PRF	  6

/* An address (ADRS): layer, tree, type and three type-specific words, big-endian. */
struct slhdsa_adrs {
	u8 b[SLHDSA_ADRS_BYTES];
};

void slhdsa_adrs_set_layer(struct slhdsa_adrs *a, u32 layer);
void slhdsa_adrs_set_tree(struct slhdsa_adrs *a, u64 tree); /* the low 64 of 96 bits */
void slhdsa_adrs_set_type_and_clear(struct slhdsa_adrs *a, u32 type);
void slhdsa_adrs_set_key_pair(struct slhdsa_adrs *a, u32 key_pair);
void slhdsa_adrs_set_chain(struct slhdsa_adrs *a, u32 chain); /* also tree height */
void slhdsa_adrs_set_hash(struct slhdsa_adrs *a, u32 hash);   /* also tree index */
u32 slhdsa_adrs_get_key_pair(const struct slhdsa_adrs *a);

/*
 * The tweakable hash functions for SHAKE (section 11.1): PRF, and T_l over l n-byte
 * blocks (F is T_1, H is T_2). out may overlap in.
 */
void slhdsa_prf(u8 out[SLHDSA_N], const u8 pk_seed[SLHDSA_N], const u8 sk_seed[SLHDSA_N],
		const struct slhdsa_adrs *a);
void slhdsa_t(u8 out[SLHDSA_N], const u8 pk_seed[SLHDSA_N], const struct slhdsa_adrs *a,
	      const u8 *in, usize blocks);

/* Algorithm 4, base_2b: out_len digits of b bits each, most significant first. */
void slhdsa_base_2b(u32 *out, const u8 *in, u32 b, u32 out_len);

/* Algorithm 5, chain: s steps of F along a chain from x, starting at step i. */
void slhdsa_chain(u8 out[SLHDSA_N], const u8 x[SLHDSA_N], u32 i, u32 s, const u8 pk_seed[SLHDSA_N],
		  struct slhdsa_adrs *a);

/* Algorithms 6-8: WOTS+ public key, signature of an n-byte message, and the public key
 * computed back from a signature. a gives the layer, tree and key pair. */
void slhdsa_wots_pkgen(u8 pk[SLHDSA_N], const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
		       struct slhdsa_adrs *a);
void slhdsa_wots_sign(u8 sig[SLHDSA_LEN * SLHDSA_N], const u8 m[SLHDSA_N],
		      const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
		      struct slhdsa_adrs *a);
void slhdsa_wots_pk_from_sig(u8 pk[SLHDSA_N], const u8 sig[SLHDSA_LEN * SLHDSA_N],
			     const u8 m[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
			     struct slhdsa_adrs *a);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_SLHDSA_H */
