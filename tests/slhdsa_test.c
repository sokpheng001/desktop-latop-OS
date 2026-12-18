/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Tests of the SLH-DSA building blocks (lib/slhdsa.c, FIPS 205): the address layout byte
 * by byte, base_2b, chains that join (s steps then t steps equal s + t steps), and WOTS+:
 * the public key computed back from a signature equals the generated one, and a changed
 * message, signature, address or seed gives a different key. The hypertree: a signature
 * verifies against the top tree's root, and a changed signature byte, message, leaf or
 * tree index is rejected. With "gen": prints PRF, F, H, chain, WOTS+, XMSS and hypertree
 * outputs for fixed inputs, compared by tests/slhdsa_test.sh with a Python implementation
 * of the same FIPS 205 algorithms.
 */

#include "lib/slhdsa.h"
#include "lib/string.h"

int puts(const char *s);
int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

static bool same(const u8 *a, const u8 *b, usize n)
{
	u8 d = 0;

	for (usize i = 0; i < n; i++)
		d |= a[i] ^ b[i];
	return d == 0;
}

static void fill(u8 *p, usize n, u32 seed)
{
	for (usize i = 0; i < n; i++)
		p[i] = (u8)(seed * 31u + i * 7u + (i >> 3));
}

static void print_hex(const char *name, const u8 *p, usize n)
{
	printf("%s ", name);
	for (usize i = 0; i < n; i++)
		printf("%02x", p[i]);
	printf("\n");
}

/* The test address: layer 3, tree 0x0102030405060708, a WOTS_HASH address of key pair 9. */
static struct slhdsa_adrs test_adrs(void)
{
	struct slhdsa_adrs a = {{0}};

	slhdsa_adrs_set_layer(&a, 3);
	slhdsa_adrs_set_tree(&a, 0x0102030405060708ull);
	slhdsa_adrs_set_type_and_clear(&a, SLHDSA_WOTS_HASH);
	slhdsa_adrs_set_key_pair(&a, 9);
	return a;
}

static void test_adrs_layout(void)
{
	struct slhdsa_adrs a = {{0}};
	static const u8 want[SLHDSA_ADRS_BYTES] = {
	    0, 0, 0, 3, 0, 0, 0, 0, 1, 2, 3, 4, 5,    6,    7,	  8,
	    0, 0, 0, 1, 0, 0, 0, 9, 0, 0, 1, 2, 0xaa, 0xbb, 0xcc, 0xdd,
	};

	memset(a.b, 0xee, sizeof(a.b));
	slhdsa_adrs_set_layer(&a, 3);
	slhdsa_adrs_set_tree(&a, 0x0102030405060708ull);
	slhdsa_adrs_set_type_and_clear(&a, SLHDSA_WOTS_PK);
	slhdsa_adrs_set_key_pair(&a, 9);
	slhdsa_adrs_set_chain(&a, 0x102);
	slhdsa_adrs_set_hash(&a, 0xaabbccdd);
	check(same(a.b, want, sizeof(want)), "FAIL slhdsa: address layout wrong");
	check(slhdsa_adrs_get_key_pair(&a) == 9, "FAIL slhdsa: key pair address not read back");
	slhdsa_adrs_set_type_and_clear(&a, SLHDSA_TREE);
	check(a.b[19] == SLHDSA_TREE && a.b[20] == 0 && a.b[27] == 0 && a.b[31] == 0 &&
		  a.b[15] == 8,
	      "FAIL slhdsa: setting the type did not clear exactly the last three words");
}

static void test_base_2b(void)
{
	static const u8 in[3] = {0x12, 0x34, 0x56};
	u32 d4[6], d6[4], d12[2];

	slhdsa_base_2b(d4, in, 4, 6);
	check(d4[0] == 1 && d4[1] == 2 && d4[2] == 3 && d4[3] == 4 && d4[4] == 5 && d4[5] == 6,
	      "FAIL slhdsa: base_2b with 4-bit digits");
	slhdsa_base_2b(d6, in, 6, 4); /* 000100 100011 010001 010110 */
	check(d6[0] == 4 && d6[1] == 35 && d6[2] == 17 && d6[3] == 22,
	      "FAIL slhdsa: base_2b with 6-bit digits");
	slhdsa_base_2b(d12, in, 12, 2);
	check(d12[0] == 0x123 && d12[1] == 0x456, "FAIL slhdsa: base_2b with 12-bit digits");
}

static void test_chain(void)
{
	u8 seed[SLHDSA_N], x[SLHDSA_N], a3[SLHDSA_N], a7[SLHDSA_N], b[SLHDSA_N];
	struct slhdsa_adrs a = test_adrs();

	fill(seed, sizeof(seed), 1);
	fill(x, sizeof(x), 2);
	slhdsa_adrs_set_chain(&a, 5);
	slhdsa_chain(a7, x, 0, 7, seed, &a);
	slhdsa_chain(a3, x, 0, 3, seed, &a);
	slhdsa_chain(b, a3, 3, 4, seed, &a);
	check(same(b, a7, SLHDSA_N), "FAIL slhdsa: 3 + 4 chain steps differ from 7");
	slhdsa_chain(b, x, 0, 0, seed, &a);
	check(same(b, x, SLHDSA_N), "FAIL slhdsa: a chain of 0 steps changed its input");
	slhdsa_chain(b, a3, 2, 4, seed, &a);
	check(!same(b, a7, SLHDSA_N), "FAIL slhdsa: chain steps ignore their position");
}

static void test_wots(void)
{
	u8 sk_seed[SLHDSA_N], pk_seed[SLHDSA_N], m[SLHDSA_N], pk[SLHDSA_N], got[SLHDSA_N];
	static u8 sig[SLHDSA_LEN * SLHDSA_N];
	struct slhdsa_adrs a = test_adrs();

	fill(sk_seed, sizeof(sk_seed), 3);
	fill(pk_seed, sizeof(pk_seed), 4);
	fill(m, sizeof(m), 5);
	slhdsa_wots_pkgen(pk, sk_seed, pk_seed, &a);
	a = test_adrs();
	slhdsa_wots_sign(sig, m, sk_seed, pk_seed, &a);
	a = test_adrs();
	slhdsa_wots_pk_from_sig(got, sig, m, pk_seed, &a);
	check(same(got, pk, SLHDSA_N), "FAIL slhdsa: WOTS+ key from the signature differs");

	m[7] ^= 0x10;
	a = test_adrs();
	slhdsa_wots_pk_from_sig(got, sig, m, pk_seed, &a);
	check(!same(got, pk, SLHDSA_N), "FAIL slhdsa: WOTS+ accepted a changed message");
	m[7] ^= 0x10;
	sig[SLHDSA_LEN * SLHDSA_N - 1] ^= 1; /* in a checksum chain */
	a = test_adrs();
	slhdsa_wots_pk_from_sig(got, sig, m, pk_seed, &a);
	check(!same(got, pk, SLHDSA_N), "FAIL slhdsa: WOTS+ accepted a changed signature");
	sig[SLHDSA_LEN * SLHDSA_N - 1] ^= 1;
	a = test_adrs();
	slhdsa_adrs_set_key_pair(&a, 10);
	slhdsa_wots_pk_from_sig(got, sig, m, pk_seed, &a);
	check(!same(got, pk, SLHDSA_N), "FAIL slhdsa: WOTS+ key ignores its address");
	pk_seed[0] ^= 1;
	a = test_adrs();
	slhdsa_wots_pk_from_sig(got, sig, m, pk_seed, &a);
	check(!same(got, pk, SLHDSA_N), "FAIL slhdsa: WOTS+ key ignores the public seed");
}

/* Fixed hypertree inputs: a 56-bit tree index and a leaf (h - h' = 56 bits, h' = 8). */
#define HT_TREE 0x00a1b2c3d4e5f607ull
#define HT_LEAF 0x5au

static u8 ht_sig[SLHDSA_HT_SIG_BYTES];

/* The top tree's root (the public key's root): layer d - 1, tree 0. */
static void top_root(u8 root[SLHDSA_N], const u8 *sk_seed, const u8 *pk_seed)
{
	struct slhdsa_adrs a = {{0}};

	slhdsa_adrs_set_layer(&a, SLHDSA_D - 1);
	slhdsa_xmss_node(root, sk_seed, 0, SLHDSA_HP, pk_seed, &a);
}

static void test_ht(void)
{
	u8 sk_seed[SLHDSA_N], pk_seed[SLHDSA_N], m[SLHDSA_N], root[SLHDSA_N];

	fill(sk_seed, sizeof(sk_seed), 3);
	fill(pk_seed, sizeof(pk_seed), 4);
	fill(m, sizeof(m), 5);
	top_root(root, sk_seed, pk_seed);
	slhdsa_ht_sign(ht_sig, m, sk_seed, pk_seed, HT_TREE, HT_LEAF);
	check(slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF, root),
	      "FAIL slhdsa: a hypertree signature was rejected");
	check(!slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF ^ 1, root),
	      "FAIL slhdsa: a hypertree signature verified for another leaf");
	check(!slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE ^ (1ull << 40), HT_LEAF, root),
	      "FAIL slhdsa: a hypertree signature verified for another tree");
	/* Every byte of the root counts: one differing only in its last byte is not it. */
	root[SLHDSA_N - 1] ^= 1;
	check(!slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF, root),
	      "FAIL slhdsa: a hypertree signature verified for another root");
	root[SLHDSA_N - 1] ^= 1;
	m[0] ^= 1;
	check(!slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF, root),
	      "FAIL slhdsa: a hypertree signature verified for another message");
	m[0] ^= 1;
	/* A byte in each layer: its WOTS+ part, then its authentication path. */
	for (u32 j = 0; j < SLHDSA_D; j++) {
		usize at = j * SLHDSA_XMSS_SIG_BYTES + (j & 1 ? SLHDSA_WOTS_SIG_BYTES + j : j * 9);

		ht_sig[at] ^= 0x80;
		check(!slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF, root),
		      "FAIL slhdsa: a changed hypertree signature verified");
		ht_sig[at] ^= 0x80;
	}
	check(slhdsa_ht_verify(m, ht_sig, pk_seed, HT_TREE, HT_LEAF, root),
	      "FAIL slhdsa: the restored hypertree signature was rejected");
}

static void gen(void)
{
	u8 sk_seed[SLHDSA_N], pk_seed[SLHDSA_N], m[SLHDSA_N], out[SLHDSA_N];
	u8 two[2 * SLHDSA_N];
	static u8 sig[SLHDSA_LEN * SLHDSA_N];
	struct slhdsa_adrs a = test_adrs();

	fill(sk_seed, sizeof(sk_seed), 3);
	fill(pk_seed, sizeof(pk_seed), 4);
	fill(m, sizeof(m), 5);
	fill(two, sizeof(two), 6);
	print_hex("adrs", a.b, sizeof(a.b));
	slhdsa_prf(out, pk_seed, sk_seed, &a);
	print_hex("prf", out, SLHDSA_N);
	slhdsa_t(out, pk_seed, &a, two, 1);
	print_hex("f", out, SLHDSA_N);
	slhdsa_t(out, pk_seed, &a, two, 2);
	print_hex("h", out, SLHDSA_N);
	slhdsa_adrs_set_chain(&a, 2);
	slhdsa_chain(out, m, 4, 9, pk_seed, &a);
	print_hex("chain", out, SLHDSA_N);
	a = test_adrs();
	slhdsa_wots_pkgen(out, sk_seed, pk_seed, &a);
	print_hex("wotspk", out, SLHDSA_N);
	a = test_adrs();
	slhdsa_wots_sign(sig, m, sk_seed, pk_seed, &a);
	print_hex("wotssig", sig, sizeof(sig));

	/* XMSS: tree 5 on layer 2, its root and the signature of leaf 37. */
	static u8 xsig[SLHDSA_XMSS_SIG_BYTES];

	a = (struct slhdsa_adrs){{0}};
	slhdsa_adrs_set_layer(&a, 2);
	slhdsa_adrs_set_tree(&a, 5);
	slhdsa_xmss_node(out, sk_seed, 0, SLHDSA_HP, pk_seed, &a);
	print_hex("xmssroot", out, SLHDSA_N);
	slhdsa_xmss_sign(xsig, m, sk_seed, 37, pk_seed, &a);
	print_hex("xmsssig", xsig, sizeof(xsig));

	top_root(out, sk_seed, pk_seed);
	print_hex("htroot", out, SLHDSA_N);
	slhdsa_ht_sign(ht_sig, m, sk_seed, pk_seed, HT_TREE, HT_LEAF);
	print_hex("htsig", ht_sig, sizeof(ht_sig));
}

int main(int argc, char **argv)
{
	if (argc > 1) {
		gen();
		return 0;
	}
	(void)argv;
	test_adrs_layout();
	test_base_2b();
	test_chain();
	test_wots();
	test_ht();
	if (failures) {
		puts("slhdsa_test: FAILED");
		return 1;
	}
	puts("slhdsa_test: all passed");
	return 0;
}
