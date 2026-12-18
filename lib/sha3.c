/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * SHA-3 and SHAKE, written from NIST FIPS 202, "SHA-3 Standard: Permutation-Based Hash
 * and Extendable-Output Functions" (2015); section and algorithm numbers below refer
 * to it. The round constants and rotation offsets are not copied tables: they are
 * computed once with the standard's own Algorithms 2 and 5.
 *
 * Bytes map to lanes little-endian (B.1): byte i of the state is bits 8i..8i+7, which is
 * byte i % 8 of lane i / 8. Nothing here branches on or indexes by message data, so the
 * time taken depends only on the lengths.
 */

#include "lib/sha3.h"

#define KECCAK_ROUNDS 24
#define LANES	      25

/* Rates (block sizes) in bytes: 1600 bits minus twice the security level (6.1, 6.2). */
#define RATE_SHA3_256 136u
#define RATE_SHA3_512 72u
#define RATE_SHAKE128 168u
#define RATE_SHAKE256 136u

/* Domain bits appended to the message, then pad10*1 (B.2): SHA-3 adds 01, SHAKE 1111,
 * written least significant bit first. */
#define DOMAIN_SHA3  0x06u
#define DOMAIN_SHAKE 0x1fu
#define PAD_LAST     0x80u

static u64 round_constants[KECCAK_ROUNDS];
static u32 rho_offsets[LANES];
static bool tables_ready;

static u64 rotl(u64 v, u32 n)
{
	n &= 63;
	return n ? (v << n) | (v >> (64 - n)) : v;
}

/* Algorithm 5, rc(t): one bit of the output of an 8-bit LFSR. Bit k of r is R[k]. */
static u32 rc_bit(u32 t)
{
	u32 r = 1;

	for (u32 i = 1; i <= t % 255; i++) {
		r <<= 1; /* R = 0 || R: R[8] is now the old R[7] */
		u32 r8 = (r >> 8) & 1;

		r ^= r8 | r8 << 4 | r8 << 5 | r8 << 6;
		r &= 0xff;
	}
	return r & 1;
}

/* Round constants (3.2.5: bit 2^j - 1 of RC is rc(j + 7 ir)) and rotation offsets
 * (Algorithm 2: lane (x, y) at step t turns by (t + 1)(t + 2) / 2). */
static void make_tables(void)
{
	for (u32 ir = 0; ir < KECCAK_ROUNDS; ir++) {
		u64 rc = 0;

		for (u32 j = 0; j <= 6; j++)
			rc |= (u64)rc_bit(j + 7 * ir) << ((1u << j) - 1);
		round_constants[ir] = rc;
	}
	u32 x = 1, y = 0;

	rho_offsets[0] = 0;
	for (u32 t = 0; t < 24; t++) {
		rho_offsets[x + 5 * y] = ((t + 1) * (t + 2) / 2) % 64;
		u32 nx = y, ny = (2 * x + 3 * y) % 5;

		x = nx;
		y = ny;
	}
	tables_ready = true;
}

/* Lane (x, y) is lanes[x + 5y] (3.1.2). */
void keccak_f1600(u64 a[LANES])
{
	u64 b[LANES], c[5], d[5];

	if (!tables_ready)
		make_tables();
	for (u32 ir = 0; ir < KECCAK_ROUNDS; ir++) {
		/* theta (3.2.1) */
		for (u32 x = 0; x < 5; x++)
			c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
		for (u32 x = 0; x < 5; x++)
			d[x] = c[(x + 4) % 5] ^ rotl(c[(x + 1) % 5], 1);
		for (u32 i = 0; i < LANES; i++)
			a[i] ^= d[i % 5];
		/* rho (3.2.2) and pi (3.2.3): lane (x, y) takes lane ((x + 3y) mod 5, x). */
		for (u32 x = 0; x < 5; x++)
			for (u32 y = 0; y < 5; y++) {
				u32 src = (x + 3 * y) % 5 + 5 * x;

				b[x + 5 * y] = rotl(a[src], rho_offsets[src]);
			}
		/* chi (3.2.4) */
		for (u32 y = 0; y < 5; y++)
			for (u32 x = 0; x < 5; x++)
				a[x + 5 * y] = b[x + 5 * y] ^
					       (~b[(x + 1) % 5 + 5 * y] & b[(x + 2) % 5 + 5 * y]);
		/* iota (3.2.5) */
		a[0] ^= round_constants[ir];
	}
	for (u32 i = 0; i < LANES; i++)
		((volatile u64 *)b)[i] = 0;
}

static void xor_byte(struct sha3_ctx *c, u32 i, u8 v)
{
	c->lanes[i / 8] ^= (u64)v << (8 * (i % 8));
}

static void start(struct sha3_ctx *c, u32 rate, u8 domain)
{
	for (u32 i = 0; i < LANES; i++)
		c->lanes[i] = 0;
	c->rate = rate;
	c->pos = 0;
	c->domain = domain;
	c->squeezing = false;
}

void sha3_256_init(struct sha3_ctx *c)
{
	start(c, RATE_SHA3_256, DOMAIN_SHA3);
}

void sha3_512_init(struct sha3_ctx *c)
{
	start(c, RATE_SHA3_512, DOMAIN_SHA3);
}

void shake128_init(struct sha3_ctx *c)
{
	start(c, RATE_SHAKE128, DOMAIN_SHAKE);
}

void shake256_init(struct sha3_ctx *c)
{
	start(c, RATE_SHAKE256, DOMAIN_SHAKE);
}

void sha3_absorb(struct sha3_ctx *c, const void *data, usize len)
{
	const u8 *p = data;

	if (c->squeezing)
		return; /* the sponge only absorbs before it is first squeezed */
	for (usize i = 0; i < len; i++) {
		xor_byte(c, c->pos++, p[i]);
		if (c->pos == c->rate) {
			keccak_f1600(c->lanes);
			c->pos = 0;
		}
	}
}

void sha3_squeeze(struct sha3_ctx *c, void *out, usize len)
{
	u8 *o = out;

	if (!c->squeezing) {
		/* Domain bits and pad10*1 (5.1): the last bit of the block is always 1. */
		xor_byte(c, c->pos, c->domain);
		xor_byte(c, c->rate - 1, PAD_LAST);
		keccak_f1600(c->lanes);
		c->pos = 0;
		c->squeezing = true;
	}
	for (usize i = 0; i < len; i++) {
		if (c->pos == c->rate) {
			keccak_f1600(c->lanes);
			c->pos = 0;
		}
		o[i] = (u8)(c->lanes[c->pos / 8] >> (8 * (c->pos % 8)));
		c->pos++;
	}
}

void sha3_wipe(struct sha3_ctx *c)
{
	volatile u64 *l = c->lanes;

	for (u32 i = 0; i < LANES; i++)
		l[i] = 0;
	c->pos = 0;
}

void sha3_256(u8 out[SHA3_256_BYTES], const void *data, usize len)
{
	struct sha3_ctx c;

	sha3_256_init(&c);
	sha3_absorb(&c, data, len);
	sha3_squeeze(&c, out, SHA3_256_BYTES);
	sha3_wipe(&c);
}

void sha3_512(u8 out[SHA3_512_BYTES], const void *data, usize len)
{
	struct sha3_ctx c;

	sha3_512_init(&c);
	sha3_absorb(&c, data, len);
	sha3_squeeze(&c, out, SHA3_512_BYTES);
	sha3_wipe(&c);
}

void shake128(void *out, usize out_len, const void *data, usize len)
{
	struct sha3_ctx c;

	shake128_init(&c);
	sha3_absorb(&c, data, len);
	sha3_squeeze(&c, out, out_len);
	sha3_wipe(&c);
}

void shake256(void *out, usize out_len, const void *data, usize len)
{
	struct sha3_ctx c;

	shake256_init(&c);
	sha3_absorb(&c, data, len);
	sha3_squeeze(&c, out, out_len);
	sha3_wipe(&c);
}
