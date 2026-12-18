/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * SLH-DSA (NIST FIPS 205, "Stateless Hash-Based Digital Signature Standard", 2024)
 * building blocks for SLH-DSA-SHAKE-256s: addresses (section 4.2), the SHAKE tweakable
 * hash functions (section 11.1), base_2b and the WOTS+ one-time signature (Algorithms 4-8),
 * XMSS and the hypertree (9-13), FORS (14-17), and pure SLH-DSA (18-20, 22, 24).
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

#define A_MASK	   ((1u << SLHDSA_A) - 1)
#define MD_BYTES   ((SLHDSA_K * SLHDSA_A + 7) / 8)	      /* 39 */
#define TREE_BYTES ((SLHDSA_H - SLHDSA_H / SLHDSA_D + 7) / 8) /* 7 */
#define LEAF_BYTES ((SLHDSA_H / SLHDSA_D + 7) / 8)	      /* 1 */
#define TREE_BITS  (SLHDSA_H - SLHDSA_H / SLHDSA_D)	      /* 56 */

/* Algorithm 14: the FORS secret value with index idx (over all k trees). */
static void fors_sk(u8 out[SLHDSA_N], const u8 sk_seed[SLHDSA_N], const u8 pk_seed[SLHDSA_N],
		    const struct slhdsa_adrs *a, u32 idx)
{
	struct slhdsa_adrs sk_adrs = *a;

	slhdsa_adrs_set_type_and_clear(&sk_adrs, SLHDSA_FORS_PRF);
	slhdsa_adrs_set_key_pair(&sk_adrs, slhdsa_adrs_get_key_pair(a));
	slhdsa_adrs_set_hash(&sk_adrs, idx); /* tree index */
	slhdsa_prf(out, pk_seed, sk_seed, &sk_adrs);
}

/* Algorithm 15: node i at height z of the FORS trees (recursion depth a). */
static void fors_node(u8 out[SLHDSA_N], const u8 sk_seed[SLHDSA_N], u32 i, u32 z,
		      const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a)
{
	u8 children[2 * SLHDSA_N];

	if (z == 0) {
		u8 sk[SLHDSA_N];

		fors_sk(sk, sk_seed, pk_seed, a, i);
		slhdsa_adrs_set_chain(a, 0); /* tree height */
		slhdsa_adrs_set_hash(a, i);  /* tree index */
		slhdsa_t(out, pk_seed, a, sk, 1);
		wipe(sk, sizeof(sk));
		return;
	}
	fors_node(children, sk_seed, 2 * i, z - 1, pk_seed, a);
	fors_node(children + SLHDSA_N, sk_seed, 2 * i + 1, z - 1, pk_seed, a);
	slhdsa_adrs_set_chain(a, z);
	slhdsa_adrs_set_hash(a, i);
	slhdsa_t(out, pk_seed, a, children, 2);
}

/* Algorithm 16. */
void slhdsa_fors_sign(u8 sig[SLHDSA_FORS_SIG_BYTES], const u8 *md, const u8 sk_seed[SLHDSA_N],
		      const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a)
{
	u32 indices[SLHDSA_K];

	slhdsa_base_2b(indices, md, SLHDSA_A, SLHDSA_K);
	for (u32 i = 0; i < SLHDSA_K; i++) {
		u8 *part = sig + i * (1 + SLHDSA_A) * SLHDSA_N;

		fors_sk(part, sk_seed, pk_seed, a, (i << SLHDSA_A) + indices[i]);
		for (u32 j = 0; j < SLHDSA_A; j++) {
			u32 s = (indices[i] >> j) ^ 1;

			fors_node(part + (1 + j) * SLHDSA_N, sk_seed, (i << (SLHDSA_A - j)) + s, j,
				  pk_seed, a);
		}
	}
}

/* Algorithm 17. */
void slhdsa_fors_pk_from_sig(u8 pk[SLHDSA_N], const u8 sig[SLHDSA_FORS_SIG_BYTES], const u8 *md,
			     const u8 pk_seed[SLHDSA_N], struct slhdsa_adrs *a)
{
	u32 indices[SLHDSA_K];
	u8 roots[SLHDSA_K * SLHDSA_N], pair[2 * SLHDSA_N];
	struct slhdsa_adrs pk_adrs = *a;

	slhdsa_base_2b(indices, md, SLHDSA_A, SLHDSA_K);
	for (u32 i = 0; i < SLHDSA_K; i++) {
		const u8 *part = sig + i * (1 + SLHDSA_A) * SLHDSA_N;
		u8 *node = roots + i * SLHDSA_N;
		u32 index = (i << SLHDSA_A) + indices[i];

		slhdsa_adrs_set_chain(a, 0);
		slhdsa_adrs_set_hash(a, index);
		slhdsa_t(node, pk_seed, a, part, 1);
		for (u32 j = 0; j < SLHDSA_A; j++) {
			bool right = (indices[i] >> j) & 1;

			index >>= 1;
			slhdsa_adrs_set_chain(a, j + 1);
			slhdsa_adrs_set_hash(a, index);
			memcpy(pair + (right ? SLHDSA_N : 0), node, SLHDSA_N);
			memcpy(pair + (right ? 0 : SLHDSA_N), part + (1 + j) * SLHDSA_N, SLHDSA_N);
			slhdsa_t(node, pk_seed, a, pair, 2);
		}
	}
	slhdsa_adrs_set_type_and_clear(&pk_adrs, SLHDSA_FORS_ROOTS);
	slhdsa_adrs_set_key_pair(&pk_adrs, slhdsa_adrs_get_key_pair(a));
	slhdsa_t(pk, pk_seed, &pk_adrs, roots, SLHDSA_K);
}

/* Algorithm 18. */
void slhdsa_keygen_internal(u8 pk[SLHDSA_PK_BYTES], u8 sk[SLHDSA_SK_BYTES],
			    const u8 sk_seed[SLHDSA_N], const u8 sk_prf[SLHDSA_N],
			    const u8 pk_seed[SLHDSA_N])
{
	struct slhdsa_adrs a = {{0}};

	slhdsa_adrs_set_layer(&a, SLHDSA_D - 1);
	memcpy(sk, sk_seed, SLHDSA_N);
	memcpy(sk + SLHDSA_N, sk_prf, SLHDSA_N);
	memcpy(sk + 2 * SLHDSA_N, pk_seed, SLHDSA_N);
	slhdsa_xmss_node(sk + 3 * SLHDSA_N, sk_seed, 0, SLHDSA_HP, pk_seed, &a);
	memcpy(pk, sk + 2 * SLHDSA_N, 2 * SLHDSA_N);
}

/*
 * The message as signed: an optional prefix (pure SLH-DSA's 0, context length, context),
 * then the message. Absorbed in pieces, so the message is never copied.
 */
struct msg {
	const u8 *ctx, *m;
	usize ctx_len, m_len;
	u8 head[2];
	bool external;
};

static void absorb_msg(struct sha3_ctx *c, const struct msg *msg)
{
	if (msg->external) {
		sha3_absorb(c, msg->head, sizeof(msg->head));
		sha3_absorb(c, msg->ctx, msg->ctx_len);
	}
	sha3_absorb(c, msg->m, msg->m_len);
}

/* H_msg (section 11.1): the digest, split into md, the tree index and the leaf index. */
static void digest(u8 md[MD_BYTES], u64 *idx_tree, u32 *idx_leaf, const u8 r[SLHDSA_N],
		   const u8 pk[SLHDSA_PK_BYTES], const struct msg *msg)
{
	struct sha3_ctx c;
	u8 d[SLHDSA_M];
	u64 tree = 0;
	u32 leaf = 0;

	shake256_init(&c);
	sha3_absorb(&c, r, SLHDSA_N);
	sha3_absorb(&c, pk, SLHDSA_PK_BYTES);
	absorb_msg(&c, msg);
	sha3_squeeze(&c, d, sizeof(d));
	sha3_wipe(&c);
	memcpy(md, d, MD_BYTES);
	for (u32 i = 0; i < TREE_BYTES; i++)
		tree = tree << 8 | d[MD_BYTES + i];
	for (u32 i = 0; i < LEAF_BYTES; i++)
		leaf = leaf << 8 | d[MD_BYTES + TREE_BYTES + i];
	*idx_tree = TREE_BITS < 64 ? tree & ((1ull << TREE_BITS) - 1) : tree;
	*idx_leaf = leaf & ((1u << (SLHDSA_H / SLHDSA_D)) - 1);
}

static void sign_msg(u8 sig[SLHDSA_SIG_BYTES], const struct msg *msg, const u8 sk[SLHDSA_SK_BYTES],
		     const u8 *addrnd)
{
	const u8 *sk_seed = sk, *sk_prf = sk + SLHDSA_N, *pk = sk + 2 * SLHDSA_N;
	u8 *fors = sig + SLHDSA_N, *ht = fors + SLHDSA_FORS_SIG_BYTES;
	struct slhdsa_adrs a = {{0}};
	struct sha3_ctx c;
	u8 md[MD_BYTES], pk_fors[SLHDSA_N];
	u64 idx_tree;
	u32 idx_leaf;

	/* R = PRF_msg(SK.prf, opt_rand, M); opt_rand is PK.seed when deterministic. */
	shake256_init(&c);
	sha3_absorb(&c, sk_prf, SLHDSA_N);
	sha3_absorb(&c, addrnd ? addrnd : pk, SLHDSA_N);
	absorb_msg(&c, msg);
	sha3_squeeze(&c, sig, SLHDSA_N);
	sha3_wipe(&c);

	digest(md, &idx_tree, &idx_leaf, sig, pk, msg);
	slhdsa_adrs_set_tree(&a, idx_tree);
	slhdsa_adrs_set_type_and_clear(&a, SLHDSA_FORS_TREE);
	slhdsa_adrs_set_key_pair(&a, idx_leaf);
	slhdsa_fors_sign(fors, md, sk_seed, pk, &a);
	slhdsa_fors_pk_from_sig(pk_fors, fors, md, pk, &a);
	slhdsa_ht_sign(ht, pk_fors, sk_seed, pk, idx_tree, idx_leaf);
}

static bool verify_msg(const struct msg *msg, const u8 *sig, usize sig_len,
		       const u8 pk[SLHDSA_PK_BYTES])
{
	const u8 *fors = sig + SLHDSA_N, *ht = fors + SLHDSA_FORS_SIG_BYTES;
	struct slhdsa_adrs a = {{0}};
	u8 md[MD_BYTES], pk_fors[SLHDSA_N];
	u64 idx_tree;
	u32 idx_leaf;

	if (sig_len != SLHDSA_SIG_BYTES)
		return false;
	digest(md, &idx_tree, &idx_leaf, sig, pk, msg);
	slhdsa_adrs_set_tree(&a, idx_tree);
	slhdsa_adrs_set_type_and_clear(&a, SLHDSA_FORS_TREE);
	slhdsa_adrs_set_key_pair(&a, idx_leaf);
	slhdsa_fors_pk_from_sig(pk_fors, fors, md, pk, &a);
	return slhdsa_ht_verify(pk_fors, ht, pk, idx_tree, idx_leaf, pk + SLHDSA_N);
}

/* Algorithm 19. */
void slhdsa_sign_internal(u8 sig[SLHDSA_SIG_BYTES], const u8 *m, usize m_len,
			  const u8 sk[SLHDSA_SK_BYTES], const u8 *addrnd)
{
	struct msg msg = {.m = m, .m_len = m_len};

	sign_msg(sig, &msg, sk, addrnd);
}

/* Algorithm 20. */
bool slhdsa_verify_internal(const u8 *m, usize m_len, const u8 *sig, usize sig_len,
			    const u8 pk[SLHDSA_PK_BYTES])
{
	struct msg msg = {.m = m, .m_len = m_len};

	return verify_msg(&msg, sig, sig_len, pk);
}

static struct msg external_msg(const u8 *m, usize m_len, const u8 *ctx, usize ctx_len)
{
	return (struct msg){.m = m,
			    .m_len = m_len,
			    .ctx = ctx,
			    .ctx_len = ctx_len,
			    .head = {0, (u8)ctx_len},
			    .external = true};
}

/* Algorithm 22. */
int slhdsa_sign(u8 sig[SLHDSA_SIG_BYTES], const u8 *m, usize m_len, const u8 *ctx, usize ctx_len,
		const u8 sk[SLHDSA_SK_BYTES], const u8 *addrnd)
{
	if (ctx_len > SLHDSA_CTX_MAX)
		return -1;
	struct msg msg = external_msg(m, m_len, ctx, ctx_len);

	sign_msg(sig, &msg, sk, addrnd);
	return 0;
}

/* Algorithm 24. */
bool slhdsa_verify(const u8 *m, usize m_len, const u8 *sig, usize sig_len, const u8 *ctx,
		   usize ctx_len, const u8 pk[SLHDSA_PK_BYTES])
{
	if (ctx_len > SLHDSA_CTX_MAX)
		return false;
	struct msg msg = external_msg(m, m_len, ctx, ctx_len);

	return verify_msg(&msg, sig, sig_len, pk);
}
