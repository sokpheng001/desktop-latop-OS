/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * SLH-DSA (NIST FIPS 205, "Stateless Hash-Based Digital Signature Standard", 2024)
 * building blocks for SLH-DSA-SHAKE-256s: addresses (section 4.2), the SHAKE tweakable
 * hash functions (section 11.1), base_2b and the WOTS+ one-time signature (Algorithms 4-8).
 * The design is SPHINCS+ (Bernstein, Hulsing, Kolbl, Niederhagen, Rijneveld and
 * Schwabe, "The SPHINCS+ Signature Framework", ACM CCS 2019).
 *
 * Nothing here branches on or indexes by a secret: the message digits that pick chain
 * lengths are public in SLH-DSA. Secret chain starts are wiped after use.
 */

#include "lib/slhdsa.h"
#include "lib/sha3.h"
#include "lib/string.h"

/* Byte offsets of the address fields (FIPS 205, figure 2). */
#define ADRS_LAYER    0
#define ADRS_TREE     4 /* 12 bytes */
#define ADRS_TYPE     16
#define ADRS_WORD1    20 /* key pair address */
#define ADRS_WORD2    24 /* chain address, tree height */
#define ADRS_WORD3    28 /* hash address, tree index */
#define ADRS_TREE_LOW 8	 /* the tree address's low 64 bits start here */

static void wipe(void *p, usize n)
{
	volatile u8 *b = p;

	while (n--)
		*b++ = 0;
}

static void put_be32(u8 *p, u32 v)
{
	p[0] = (u8)(v >> 24);
	p[1] = (u8)(v >> 16);
	p[2] = (u8)(v >> 8);
	p[3] = (u8)v;
}

void slhdsa_adrs_set_layer(struct slhdsa_adrs *a, u32 layer)
{
	put_be32(a->b + ADRS_LAYER, layer);
}

void slhdsa_adrs_set_tree(struct slhdsa_adrs *a, u64 tree)
{
	put_be32(a->b + ADRS_TREE, 0);
	put_be32(a->b + ADRS_TREE_LOW, (u32)(tree >> 32));
	put_be32(a->b + ADRS_TREE_LOW + 4, (u32)tree);
}

void slhdsa_adrs_set_type_and_clear(struct slhdsa_adrs *a, u32 type)
{
	put_be32(a->b + ADRS_TYPE, type);
	memset(a->b + ADRS_WORD1, 0, SLHDSA_ADRS_BYTES - ADRS_WORD1);
}

void slhdsa_adrs_set_key_pair(struct slhdsa_adrs *a, u32 key_pair)
{
	put_be32(a->b + ADRS_WORD1, key_pair);
}

void slhdsa_adrs_set_chain(struct slhdsa_adrs *a, u32 chain)
{
	put_be32(a->b + ADRS_WORD2, chain);
}

void slhdsa_adrs_set_hash(struct slhdsa_adrs *a, u32 hash)
{
	put_be32(a->b + ADRS_WORD3, hash);
}

u32 slhdsa_adrs_get_key_pair(const struct slhdsa_adrs *a)
{
	const u8 *p = a->b + ADRS_WORD1;

	return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/* PRF(PK.seed, SK.seed, ADRS) = SHAKE256(PK.seed || ADRS || SK.seed, 8n). */
void slhdsa_prf(u8 out[SLHDSA_N], const u8 pk_seed[SLHDSA_N], const u8 sk_seed[SLHDSA_N],
		const struct slhdsa_adrs *a)
{
	struct sha3_ctx c;

	shake256_init(&c);
	sha3_absorb(&c, pk_seed, SLHDSA_N);
	sha3_absorb(&c, a->b, SLHDSA_ADRS_BYTES);
	sha3_absorb(&c, sk_seed, SLHDSA_N);
	sha3_squeeze(&c, out, SLHDSA_N);
	sha3_wipe(&c);
}

/* T_l(PK.seed, ADRS, M) = SHAKE256(PK.seed || ADRS || M, 8n), M being l n-byte blocks. */
void slhdsa_t(u8 out[SLHDSA_N], const u8 pk_seed[SLHDSA_N], const struct slhdsa_adrs *a,
	      const u8 *in, usize blocks)
{
	struct sha3_ctx c;

	shake256_init(&c);
	sha3_absorb(&c, pk_seed, SLHDSA_N);
	sha3_absorb(&c, a->b, SLHDSA_ADRS_BYTES);
	sha3_absorb(&c, in, blocks * SLHDSA_N);
	sha3_squeeze(&c, out, SLHDSA_N);
	sha3_wipe(&c);
}

/* Algorithm 4: the input read as a big-endian bit string, cut into b-bit digits. */
void slhdsa_base_2b(u32 *out, const u8 *in, u32 b, u32 out_len)
{
	u32 pos = 0, bits = 0;
	u64 total = 0;

	for (u32 i = 0; i < out_len; i++) {
		while (bits < b) {
			total = total << 8 | in[pos++];
			bits += 8;
		}
		bits -= b;
		out[i] = (u32)(total >> bits) & ((1u << b) - 1);
	}
}

/* Algorithm 5. */
void slhdsa_chain(u8 out[SLHDSA_N], const u8 x[SLHDSA_N], u32 i, u32 s, const u8 pk_seed[SLHDSA_N],
		  struct slhdsa_adrs *a)
{
	if (out != x)
		memcpy(out, x, SLHDSA_N);
	for (u32 j = i; j < i + s; j++) {
		slhdsa_adrs_set_hash(a, j);
		slhdsa_t(out, pk_seed, a, out, 1);
	}
}

/* The message digits and checksum digits of Algorithms 7 and 8. */
static void wots_digits(u32 msg[SLHDSA_LEN], const u8 m[SLHDSA_N])
{
	u32 csum = 0;
	u8 cbytes[(SLHDSA_LEN2 * SLHDSA_LG_W + 7) / 8];

	slhdsa_base_2b(msg, m, SLHDSA_LG_W, SLHDSA_LEN1);
	for (u32 i = 0; i < SLHDSA_LEN1; i++)
		csum += SLHDSA_W - 1 - msg[i];
	/* Left-align the checksum in whole bytes: (8 - len2 lg_w mod 8) mod 8 bits. */
	csum <<= (8 - (SLHDSA_LEN2 * SLHDSA_LG_W) % 8) % 8;
	for (u32 k = 0; k < sizeof(cbytes); k++)
		cbytes[k] = (u8)(csum >> (8 * (sizeof(cbytes) - 1 - k)));
	slhdsa_base_2b(msg + SLHDSA_LEN1, cbytes, SLHDSA_LG_W, SLHDSA_LEN2);
}

/* The secret start of chain i: PRF under a WOTS_PRF address with the same key pair. */
static void wots_sk(u8 sk[SLHDSA_N], u32 i, const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
		    const struct slhdsa_adrs *a)
{
	struct slhdsa_adrs sk_adrs = *a;

	slhdsa_adrs_set_type_and_clear(&sk_adrs, SLHDSA_WOTS_PRF);
	slhdsa_adrs_set_key_pair(&sk_adrs, slhdsa_adrs_get_key_pair(a));
	slhdsa_adrs_set_chain(&sk_adrs, i);
	slhdsa_prf(sk, pk_seed, sk_seed, &sk_adrs);
}

/* The public key from the chain ends: T_len under a WOTS_PK address. */
static void wots_compress(u8 pk[SLHDSA_N], const u8 ends[SLHDSA_LEN * SLHDSA_N],
			  const u8 pk_seed[SLHDSA_N], const struct slhdsa_adrs *a)
{
	struct slhdsa_adrs pk_adrs = *a;

	slhdsa_adrs_set_type_and_clear(&pk_adrs, SLHDSA_WOTS_PK);
	slhdsa_adrs_set_key_pair(&pk_adrs, slhdsa_adrs_get_key_pair(a));
	slhdsa_t(pk, pk_seed, &pk_adrs, ends, SLHDSA_LEN);
}

/* Algorithm 6. */
void slhdsa_wots_pkgen(u8 pk[SLHDSA_N], const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
		       struct slhdsa_adrs *a)
{
	u8 ends[SLHDSA_LEN * SLHDSA_N];
	u8 sk[SLHDSA_N];

	for (u32 i = 0; i < SLHDSA_LEN; i++) {
		wots_sk(sk, i, sk_seed, pk_seed, a);
		slhdsa_adrs_set_chain(a, i);
		slhdsa_chain(ends + i * SLHDSA_N, sk, 0, SLHDSA_W - 1, pk_seed, a);
	}
	wipe(sk, sizeof(sk));
	wots_compress(pk, ends, pk_seed, a);
}

/* Algorithm 7. */
void slhdsa_wots_sign(u8 sig[SLHDSA_LEN * SLHDSA_N], const u8 m[SLHDSA_N],
		      const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a)
{
	u32 msg[SLHDSA_LEN];
	u8 sk[SLHDSA_N];

	wots_digits(msg, m);
	for (u32 i = 0; i < SLHDSA_LEN; i++) {
		wots_sk(sk, i, sk_seed, pk_seed, a);
		slhdsa_adrs_set_chain(a, i);
		slhdsa_chain(sig + i * SLHDSA_N, sk, 0, msg[i], pk_seed, a);
	}
	wipe(sk, sizeof(sk));
}

/* Algorithm 8. */
void slhdsa_wots_pk_from_sig(u8 pk[SLHDSA_N], const u8 sig[SLHDSA_LEN * SLHDSA_N],
			     const u8 m[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
			     struct slhdsa_adrs *a)
{
	u32 msg[SLHDSA_LEN];
	u8 ends[SLHDSA_LEN * SLHDSA_N];

	wots_digits(msg, m);
	for (u32 i = 0; i < SLHDSA_LEN; i++) {
		slhdsa_adrs_set_chain(a, i);
		slhdsa_chain(ends + i * SLHDSA_N, sig + i * SLHDSA_N, msg[i], SLHDSA_W - 1 - msg[i],
			     pk_seed, a);
	}
	wots_compress(pk, ends, pk_seed, a);
}

/* Algorithm 9: node i at height z, from its two children (recursion depth h'). */
void slhdsa_xmss_node(u8 out[SLHDSA_N], const u8 sk_seed[SLHDSA_N], u32 i, u32 z,
		      const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a)
{
	u8 children[2 * SLHDSA_N];

	if (z == 0) {
		slhdsa_adrs_set_type_and_clear(a, SLHDSA_WOTS_HASH);
		slhdsa_adrs_set_key_pair(a, i);
		slhdsa_wots_pkgen(out, sk_seed, pk_seed, a);
		return;
	}
	slhdsa_xmss_node(children, sk_seed, 2 * i, z - 1, pk_seed, a);
	slhdsa_xmss_node(children + SLHDSA_N, sk_seed, 2 * i + 1, z - 1, pk_seed, a);
	slhdsa_adrs_set_type_and_clear(a, SLHDSA_TREE);
	slhdsa_adrs_set_chain(a, z); /* tree height */
	slhdsa_adrs_set_hash(a, i);  /* tree index */
	slhdsa_t(out, pk_seed, a, children, 2);
}

/* Algorithm 10. */
void slhdsa_xmss_sign(u8 sig[SLHDSA_XMSS_SIG_BYTES], const u8 m[SLHDSA_N],
		      const u8 sk_seed[SLHDSA_N], u32 idx, const u8 pk_seed[SLHDSA_N],
		      struct slhdsa_adrs *a)
{
	u8 *auth = sig + SLHDSA_WOTS_SIG_BYTES;

	/* The authentication path: the sibling of each node on the way to the root. */
	for (u32 j = 0; j < SLHDSA_HP; j++)
		slhdsa_xmss_node(auth + j * SLHDSA_N, sk_seed, (idx >> j) ^ 1, j, pk_seed, a);
	slhdsa_adrs_set_type_and_clear(a, SLHDSA_WOTS_HASH);
	slhdsa_adrs_set_key_pair(a, idx);
	slhdsa_wots_sign(sig, m, sk_seed, pk_seed, a);
}

/* Algorithm 11. */
void slhdsa_xmss_pk_from_sig(u8 root[SLHDSA_N], u32 idx, const u8 sig[SLHDSA_XMSS_SIG_BYTES],
			     const u8 m[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
			     struct slhdsa_adrs *a)
{
	const u8 *auth = sig + SLHDSA_WOTS_SIG_BYTES;
	u8 pair[2 * SLHDSA_N];
	u32 index = idx;

	slhdsa_adrs_set_type_and_clear(a, SLHDSA_WOTS_HASH);
	slhdsa_adrs_set_key_pair(a, idx);
	slhdsa_wots_pk_from_sig(root, sig, m, pk_seed, a);
	slhdsa_adrs_set_type_and_clear(a, SLHDSA_TREE);
	for (u32 k = 0; k < SLHDSA_HP; k++) {
		slhdsa_adrs_set_chain(a, k + 1); /* tree height */
		/* idx's bit k says whether the node so far is a left or a right child. */
		bool right = (idx >> k) & 1;

		index >>= 1;
		slhdsa_adrs_set_hash(a, index); /* tree index */
		memcpy(pair + (right ? SLHDSA_N : 0), root, SLHDSA_N);
		memcpy(pair + (right ? 0 : SLHDSA_N), auth + k * SLHDSA_N, SLHDSA_N);
		slhdsa_t(root, pk_seed, a, pair, 2);
	}
}

#define HP_MASK ((1u << SLHDSA_HP) - 1)

/* Algorithm 12. */
void slhdsa_ht_sign(u8 sig[SLHDSA_HT_SIG_BYTES], const u8 m[SLHDSA_N], const u8 sk_seed[SLHDSA_N],
		    const u8 pk_seed[SLHDSA_N], u64 idx_tree, u32 idx_leaf)
{
	struct slhdsa_adrs a = {{0}};
	u8 root[SLHDSA_N];

	slhdsa_adrs_set_tree(&a, idx_tree);
	slhdsa_xmss_sign(sig, m, sk_seed, idx_leaf, pk_seed, &a);
	slhdsa_xmss_pk_from_sig(root, idx_leaf, sig, m, pk_seed, &a);
	for (u32 j = 1; j < SLHDSA_D; j++) {
		u8 *layer = sig + j * SLHDSA_XMSS_SIG_BYTES;

		idx_leaf = (u32)idx_tree & HP_MASK;
		idx_tree >>= SLHDSA_HP;
		slhdsa_adrs_set_layer(&a, j);
		slhdsa_adrs_set_tree(&a, idx_tree);
		slhdsa_xmss_sign(layer, root, sk_seed, idx_leaf, pk_seed, &a);
		if (j < SLHDSA_D - 1)
			slhdsa_xmss_pk_from_sig(root, idx_leaf, layer, root, pk_seed, &a);
	}
}

/* Algorithm 13. The signature is untrusted, but every part of it only feeds hashes; the
 * indexes come from the verifier's own message digest. */
bool slhdsa_ht_verify(const u8 m[SLHDSA_N], const u8 sig[SLHDSA_HT_SIG_BYTES],
		      const u8 pk_seed[SLHDSA_N], u64 idx_tree, u32 idx_leaf,
		      const u8 pk_root[SLHDSA_N])
{
	struct slhdsa_adrs a = {{0}};
	u8 node[SLHDSA_N], diff = 0;

	slhdsa_adrs_set_tree(&a, idx_tree);
	slhdsa_xmss_pk_from_sig(node, idx_leaf & HP_MASK, sig, m, pk_seed, &a);
	for (u32 j = 1; j < SLHDSA_D; j++) {
		idx_leaf = (u32)idx_tree & HP_MASK;
		idx_tree >>= SLHDSA_HP;
		slhdsa_adrs_set_layer(&a, j);
		slhdsa_adrs_set_tree(&a, idx_tree);
		slhdsa_xmss_pk_from_sig(node, idx_leaf, sig + j * SLHDSA_XMSS_SIG_BYTES, node,
					pk_seed, &a);
	}
	for (u32 i = 0; i < SLHDSA_N; i++)
		diff |= node[i] ^ pk_root[i];
	return diff == 0;
}
