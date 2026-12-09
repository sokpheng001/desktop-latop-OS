/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * SLH-DSA (NIST FIPS 205) building blocks (lib/slhdsa.c) for the parameter set
 * SLH-DSA-SHAKE-256s, the boot chain's signature: addresses (section 4.2), the SHAKE hash
 * functions (section 11.1), the WOTS+ one-time signature (section 5), XMSS trees
 * (section 6), the hypertree (section 7), FORS (section 8) and the signature scheme
 * (sections 9 and 10, pure SLH-DSA; the pre-hash variant is not implemented).
 */

#ifndef OS001_LIB_SLHDSA_H
#define OS001_LIB_SLHDSA_H

#include "types.h"

#ifndef __ASSEMBLY__

/* SLH-DSA-SHAKE-256s (FIPS 205, table 2). */
#define SLHDSA_N	      32 /* security parameter: bytes per hash value */
#define SLHDSA_LG_W	      4	 /* bits per WOTS+ digit */
#define SLHDSA_W	      16 /* 2^lg_w */
#define SLHDSA_LEN1	      64 /* 8n / lg_w message digits */
#define SLHDSA_LEN2	      3	 /* checksum digits: floor(log2(len1 (w - 1)) / lg_w) + 1 */
#define SLHDSA_LEN	      (SLHDSA_LEN1 + SLHDSA_LEN2) /* WOTS+ chains */
#define SLHDSA_ADRS_BYTES     32
#define SLHDSA_HP	      8 /* h': height of each XMSS tree */
#define SLHDSA_D	      8 /* layers of the hypertree */
#define SLHDSA_WOTS_SIG_BYTES (SLHDSA_LEN * SLHDSA_N)
#define SLHDSA_XMSS_SIG_BYTES ((SLHDSA_LEN + SLHDSA_HP) * SLHDSA_N) /* WOTS+ sig, path */
#define SLHDSA_HT_SIG_BYTES   (SLHDSA_D * SLHDSA_XMSS_SIG_BYTES)
#define SLHDSA_H	      64 /* total hypertree height */
#define SLHDSA_A	      14 /* FORS tree height */
#define SLHDSA_K	      22 /* FORS trees */
#define SLHDSA_M	      47 /* message digest bytes */
#define SLHDSA_FORS_SIG_BYTES (SLHDSA_K * (1 + SLHDSA_A) * SLHDSA_N)
#define SLHDSA_SIG_BYTES      (SLHDSA_N + SLHDSA_FORS_SIG_BYTES + SLHDSA_HT_SIG_BYTES) /* 29792 */
#define SLHDSA_PK_BYTES	      (2 * SLHDSA_N) /* PK.seed, PK.root */
#define SLHDSA_SK_BYTES	      (4 * SLHDSA_N) /* SK.seed, SK.prf, PK.seed, PK.root */
#define SLHDSA_CTX_MAX	      255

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

/*
 * Algorithms 9-11: an XMSS tree of height h' over 2^h' WOTS+ keys. xmss_node gives node i
 * at height z; xmss_sign signs an n-byte message with leaf idx (WOTS+ signature, then the
 * authentication path); xmss_pk_from_sig computes the tree's root back from a signature.
 * a gives the layer and tree.
 */
void slhdsa_xmss_node(u8 out[SLHDSA_N], const u8 sk_seed[SLHDSA_N], u32 i, u32 z,
		      const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a);
void slhdsa_xmss_sign(u8 sig[SLHDSA_XMSS_SIG_BYTES], const u8 m[SLHDSA_N],
		      const u8 sk_seed[SLHDSA_N], u32 idx, const u8 pk_seed[SLHDSA_N],
		      struct slhdsa_adrs *a);
void slhdsa_xmss_pk_from_sig(u8 root[SLHDSA_N], u32 idx, const u8 sig[SLHDSA_XMSS_SIG_BYTES],
			     const u8 m[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
			     struct slhdsa_adrs *a);

/*
 * Algorithms 12-13: the hypertree of d layers of XMSS trees. The message is signed by
 * leaf idx_leaf of tree idx_tree on layer 0; each layer's root is signed by the layer
 * above. ht_verify returns whether the signature leads to pk_root (idx_leaf must be
 * below 2^h', idx_tree below 2^(h - h')).
 */
void slhdsa_ht_sign(u8 sig[SLHDSA_HT_SIG_BYTES], const u8 m[SLHDSA_N], const u8 sk_seed[SLHDSA_N],
		    const u8 pk_seed[SLHDSA_N], u64 idx_tree, u32 idx_leaf);
bool slhdsa_ht_verify(const u8 m[SLHDSA_N], const u8 sig[SLHDSA_HT_SIG_BYTES],
		      const u8 pk_seed[SLHDSA_N], u64 idx_tree, u32 idx_leaf,
		      const u8 pk_root[SLHDSA_N]);

/*
 * Algorithms 16-17: the FORS few-time signature of a k a-bit digest md (k secret values
 * and their authentication paths), and the FORS public key computed back from one. a is
 * a FORS_TREE address with the key pair set.
 */
void slhdsa_fors_sign(u8 sig[SLHDSA_FORS_SIG_BYTES], const u8 *md, const u8 sk_seed[SLHDSA_N],
		      const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a);
void slhdsa_fors_pk_from_sig(u8 pk[SLHDSA_N], const u8 sig[SLHDSA_FORS_SIG_BYTES], const u8 *md,
			     const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a);

/* Algorithm 18: the key pair from three n-byte seeds (from a strong random source). */
void slhdsa_keygen_internal(u8 pk[SLHDSA_PK_BYTES], u8 sk[SLHDSA_SK_BYTES],
			    const u8 sk_seed[SLHDSA_N], const u8 sk_prf[SLHDSA_N],
			    const u8 pk_seed[SLHDSA_N]);

/*
 * Algorithms 19-20: signing and verifying a message as it is. addrnd is n random bytes
 * (hedged signing) or NULL (deterministic). Verification takes the signature as untrusted
 * input of any length.
 */
void slhdsa_sign_internal(u8 sig[SLHDSA_SIG_BYTES], const u8 *m, usize m_len,
			  const u8 sk[SLHDSA_SK_BYTES], const u8 *addrnd);
bool slhdsa_verify_internal(const u8 *m, usize m_len, const u8 *sig, usize sig_len,
			    const u8 pk[SLHDSA_PK_BYTES]);

/*
 * Algorithms 22 and 24 (pure SLH-DSA): the message is signed with a context string of at
 * most 255 bytes (domain separation: 0, the context's length, the context, the message).
 * slhdsa_sign returns 0, or -1 for a context that is too long.
 */
int slhdsa_sign(u8 sig[SLHDSA_SIG_BYTES], const u8 *m, usize m_len, const u8 *ctx, usize ctx_len,
		const u8 sk[SLHDSA_SK_BYTES], const u8 *addrnd);
bool slhdsa_verify(const u8 *m, usize m_len, const u8 *sig, usize sig_len, const u8 *ctx,
		   usize ctx_len, const u8 pk[SLHDSA_PK_BYTES]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_SLHDSA_H */
