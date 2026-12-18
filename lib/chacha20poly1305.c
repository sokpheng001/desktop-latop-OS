/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * ChaCha20, Poly1305 and AEAD_CHACHA20_POLY1305, written from RFC 8439 (Y. Nir and
 * A. Langley, 2018), after D. J. Bernstein, "ChaCha, a variant of Salsa20" (2008) and
 * "The Poly1305-AES message-authentication code" (FSE 2005). ChaCha20 uses only 32-bit
 * additions, rotations and XORs, and Poly1305's arithmetic runs the same steps for every
 * value, so neither has secret-dependent branches or table lookups.
 */

#include "lib/chacha20poly1305.h"

/* Little-endian loads and stores (RFC 8439, 2.1: words are read little-endian). */
static u32 load32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void store32(u8 *p, u32 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

static void store64(u8 *p, u64 v)
{
	store32(p, (u32)v);
	store32(p + 4, (u32)(v >> 32));
}

/* Wipes that the compiler may not drop as dead stores. */
static void wipe(void *p, usize n)
{
	volatile u8 *b = p;

	while (n--)
		*b++ = 0;
}

static u32 rotl(u32 v, unsigned n)
{
	return v << n | v >> (32 - n);
}

/* Section 2.1: the quarter round on four words of the state. */
#define QUARTER_ROUND(x, a, b, c, d)                                                               \
	do {                                                                                       \
		x[a] += x[b];                                                                      \
		x[d] = rotl(x[d] ^ x[a], 16);                                                      \
		x[c] += x[d];                                                                      \
		x[b] = rotl(x[b] ^ x[c], 12);                                                      \
		x[a] += x[b];                                                                      \
		x[d] = rotl(x[d] ^ x[a], 8);                                                       \
		x[c] += x[d];                                                                      \
		x[b] = rotl(x[b] ^ x[c], 7);                                                       \
	} while (0)

/* Section 2.3: the constants "expand 32-byte k". */
#define CHACHA_C0	     0x61707865u
#define CHACHA_C1	     0x3320646eu
#define CHACHA_C2	     0x79622d32u
#define CHACHA_C3	     0x6b206574u
#define CHACHA_DOUBLE_ROUNDS 10

void chacha20_block(u8 out[CHACHA20_BLOCK_BYTES], const u8 key[CHACHA20_KEY_BYTES], u32 counter,
		    const u8 nonce[CHACHA20_NONCE_BYTES])
{
	u32 in[16], x[16];

	in[0] = CHACHA_C0;
	in[1] = CHACHA_C1;
	in[2] = CHACHA_C2;
	in[3] = CHACHA_C3;
	for (u32 i = 0; i < 8; i++)
		in[4 + i] = load32(key + 4 * i);
	in[12] = counter;
	for (u32 i = 0; i < 3; i++)
		in[13 + i] = load32(nonce + 4 * i);
	for (u32 i = 0; i < 16; i++)
		x[i] = in[i];

	/* 20 rounds: alternating column rounds and diagonal rounds. */
	for (u32 i = 0; i < CHACHA_DOUBLE_ROUNDS; i++) {
		QUARTER_ROUND(x, 0, 4, 8, 12);
		QUARTER_ROUND(x, 1, 5, 9, 13);
		QUARTER_ROUND(x, 2, 6, 10, 14);
		QUARTER_ROUND(x, 3, 7, 11, 15);
		QUARTER_ROUND(x, 0, 5, 10, 15);
		QUARTER_ROUND(x, 1, 6, 11, 12);
		QUARTER_ROUND(x, 2, 7, 8, 13);
		QUARTER_ROUND(x, 3, 4, 9, 14);
	}
	for (u32 i = 0; i < 16; i++)
		store32(out + 4 * i, x[i] + in[i]);
	wipe(in, sizeof(in));
	wipe(x, sizeof(x));
}

/*
 * Would len bytes from block `counter` on run the 32-bit counter past its last value
 * (2^32 - counter blocks are left)? The first test keeps len + 63 from overflowing.
 */
static bool too_long(usize len, u32 counter)
{
	if ((u64)len > CHACHA20POLY1305_MAX_BYTES + CHACHA20_BLOCK_BYTES)
		return true;
	return ((u64)len + CHACHA20_BLOCK_BYTES - 1) / CHACHA20_BLOCK_BYTES >
	       ((u64)1 << 32) - counter;
}

int chacha20_xor(u8 *out, const u8 *in, usize len, const u8 key[CHACHA20_KEY_BYTES], u32 counter,
		 const u8 nonce[CHACHA20_NONCE_BYTES])
{
	u8 ks[CHACHA20_BLOCK_BYTES];

	if (too_long(len, counter))
		return -1;
	while (len) {
		usize n = len < CHACHA20_BLOCK_BYTES ? len : CHACHA20_BLOCK_BYTES;

		chacha20_block(ks, key, counter++, nonce);
		for (usize i = 0; i < n; i++)
			out[i] = in[i] ^ ks[i];
		out += n;
		in += n;
		len -= n;
	}
	wipe(ks, sizeof(ks));
	return 0;
}

/*
 * Poly1305 (section 2.5): h = (h + block) * r mod p, p = 2^130 - 5, over 16-byte blocks
 * read as little-endian numbers with a 1 bit above their last byte. Numbers are held in
 * five 26-bit limbs, so the products of two limbs and their sums fit in 64 bits. Because
 * 2^130 = 5 (mod p), a product's part above 2^130 folds back multiplied by 5: limb
 * products that would land at 2^130 and above use 5 * r instead of r.
 */
#define LIMB_MASK 0x3ffffffu
#define HIBIT	  (1u << 24) /* 2^128 in the top limb (limb 4 starts at bit 104) */

void poly1305_init(struct poly1305 *p, const u8 key[POLY1305_KEY_BYTES])
{
	/* r is "clamped" (2.5): the top four bits of bytes 3, 7, 11 and 15 and the bottom
	 * two of bytes 4, 8 and 12 cleared; the masks below do this per limb. */
	u32 t0 = load32(key), t1 = load32(key + 4), t2 = load32(key + 8), t3 = load32(key + 12);

	p->r[0] = t0 & 0x3ffffffu;
	p->r[1] = (t0 >> 26 | t1 << 6) & 0x3ffff03u;
	p->r[2] = (t1 >> 20 | t2 << 12) & 0x3ffc0ffu;
	p->r[3] = (t2 >> 14 | t3 << 18) & 0x3f03fffu;
	p->r[4] = (t3 >> 8) & 0x00fffffu;
	for (u32 i = 0; i < 5; i++)
		p->h[i] = 0;
	for (u32 i = 0; i < 4; i++)
		p->s[i] = load32(key + 16 + 4 * i);
	p->used = 0;
}

/* Add one 16-byte block (with hibit set for a full block) and multiply by r. */
static void poly1305_block(struct poly1305 *p, const u8 m[16], u32 hibit)
{
	const u32 r0 = p->r[0], r1 = p->r[1], r2 = p->r[2], r3 = p->r[3], r4 = p->r[4];
	const u32 s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
	u32 t0 = load32(m), t1 = load32(m + 4), t2 = load32(m + 8), t3 = load32(m + 12);
	u64 h0 = p->h[0] + (t0 & LIMB_MASK);
	u64 h1 = p->h[1] + ((t0 >> 26 | t1 << 6) & LIMB_MASK);
	u64 h2 = p->h[2] + ((t1 >> 20 | t2 << 12) & LIMB_MASK);
	u64 h3 = p->h[3] + ((t2 >> 14 | t3 << 18) & LIMB_MASK);
	u64 h4 = p->h[4] + (t3 >> 8 | hibit);

	u64 d0 = h0 * r0 + h1 * s4 + h2 * s3 + h3 * s2 + h4 * s1;
	u64 d1 = h0 * r1 + h1 * r0 + h2 * s4 + h3 * s3 + h4 * s2;
	u64 d2 = h0 * r2 + h1 * r1 + h2 * r0 + h3 * s4 + h4 * s3;
	u64 d3 = h0 * r3 + h1 * r2 + h2 * r1 + h3 * r0 + h4 * s4;
	u64 d4 = h0 * r4 + h1 * r3 + h2 * r2 + h3 * r1 + h4 * r0;

	/* Carry each limb into the next; the carry out of limb 4 is worth 2^130 = 5. The
	 * result is only partly reduced (below 2^130 + a little), which the next block and
	 * poly1305_final allow for. */
	d1 += d0 >> 26;
	d2 += d1 >> 26;
	d3 += d2 >> 26;
	d4 += d3 >> 26;
	u64 c = d4 >> 26;

	p->h[0] = (u32)(d0 & LIMB_MASK) + (u32)(c * 5);
	p->h[1] = (u32)(d1 & LIMB_MASK) + (p->h[0] >> 26);
	p->h[0] &= LIMB_MASK;
	p->h[2] = (u32)(d2 & LIMB_MASK);
	p->h[3] = (u32)(d3 & LIMB_MASK);
	p->h[4] = (u32)(d4 & LIMB_MASK);
}

void poly1305_update(struct poly1305 *p, const u8 *m, usize len)
{
	if (p->used) {
		while (len && p->used < 16) {
			p->buf[p->used++] = *m++;
			len--;
		}
		if (p->used < 16)
			return;
		poly1305_block(p, p->buf, HIBIT);
		p->used = 0;
	}
	for (; len >= 16; m += 16, len -= 16)
		poly1305_block(p, m, HIBIT);
	while (len--)
		p->buf[p->used++] = *m++;
}

void poly1305_final(struct poly1305 *p, u8 tag[POLY1305_TAG_BYTES])
{
	/* A last partial block: its bytes, then a 1 byte, then zeros, and no 2^128 bit. */
	if (p->used) {
		p->buf[p->used++] = 1;
		while (p->used < 16)
			p->buf[p->used++] = 0;
		poly1305_block(p, p->buf, 0);
	}

	/* Carry fully, so every limb is below 2^26 and h below 2^130 + small. */
	u32 h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c;

	c = h1 >> 26, h1 &= LIMB_MASK, h2 += c;
	c = h2 >> 26, h2 &= LIMB_MASK, h3 += c;
	c = h3 >> 26, h3 &= LIMB_MASK, h4 += c;
	c = h4 >> 26, h4 &= LIMB_MASK, h0 += c * 5;
	c = h0 >> 26, h0 &= LIMB_MASK, h1 += c;

	/* g = h + 5 - 2^130 = h - p. If it is not negative (h >= p), the result is g, else h:
	 * chosen with a mask, not a branch. */
	u32 g0 = h0 + 5;
	c = g0 >> 26, g0 &= LIMB_MASK;
	u32 g1 = h1 + c;
	c = g1 >> 26, g1 &= LIMB_MASK;
	u32 g2 = h2 + c;
	c = g2 >> 26, g2 &= LIMB_MASK;
	u32 g3 = h3 + c;
	c = g3 >> 26, g3 &= LIMB_MASK;
	u32 g4 = h4 + c - (1u << 26);
	u32 use_g = (g4 >> 31) - 1; /* all ones if g4 did not go below zero */

	h0 = (h0 & ~use_g) | (g0 & use_g);
	h1 = (h1 & ~use_g) | (g1 & use_g);
	h2 = (h2 & ~use_g) | (g2 & use_g);
	h3 = (h3 & ~use_g) | (g3 & use_g);
	h4 = (h4 & ~use_g) | (g4 & use_g & LIMB_MASK);

	/* tag = (h + s) mod 2^128, as four 32-bit words. The limbs (at bits 0, 26, 52, 78
	 * and 104) are added, not ORed, so a limb one carry above 2^26 still counts right. */
	u64 f;

	f = (u64)h0 + ((u64)h1 << 26) + p->s[0];
	store32(tag, (u32)f);
	f = (f >> 32) + ((u64)h2 << 20) + p->s[1];
	store32(tag + 4, (u32)f);
	f = (f >> 32) + ((u64)h3 << 14) + p->s[2];
	store32(tag + 8, (u32)f);
	f = (f >> 32) + ((u64)h4 << 8) + p->s[3];
	store32(tag + 12, (u32)f);

	wipe(p, sizeof(*p));
}

void poly1305_mac(u8 tag[POLY1305_TAG_BYTES], const u8 *m, usize len,
		  const u8 key[POLY1305_KEY_BYTES])
{
	struct poly1305 p;

	poly1305_init(&p, key);
	poly1305_update(&p, m, len);
	poly1305_final(&p, tag);
}

bool poly1305_tag_equal(const u8 a[POLY1305_TAG_BYTES], const u8 b[POLY1305_TAG_BYTES])
{
	u32 diff = 0;

	for (u32 i = 0; i < POLY1305_TAG_BYTES; i++)
		diff |= (u32)(a[i] ^ b[i]);
	/* diff - 1 has bit 31 set only when diff was 0. */
	return (bool)(((diff - 1) >> 31) & 1);
}

/*
 * Section 2.8: the Poly1305 key is the first 32 bytes of ChaCha20 block 0 (2.6); the
 * MAC covers aad, zeros to a multiple of 16, the ciphertext, zeros to a multiple of 16,
 * then both lengths as 64-bit little-endian numbers.
 */
static void aead_tag(u8 tag[POLY1305_TAG_BYTES], const u8 *ct, usize len, const u8 *aad,
		     usize aad_len, const u8 key[CHACHA20_KEY_BYTES],
		     const u8 nonce[CHACHA20_NONCE_BYTES])
{
	static const u8 zeros[16];
	u8 block0[CHACHA20_BLOCK_BYTES], lens[16];
	struct poly1305 p;

	chacha20_block(block0, key, 0, nonce);
	poly1305_init(&p, block0);
	wipe(block0, sizeof(block0));
	poly1305_update(&p, aad, aad_len);
	poly1305_update(&p, zeros, (16 - aad_len % 16) % 16);
	poly1305_update(&p, ct, len);
	poly1305_update(&p, zeros, (16 - len % 16) % 16);
	store64(lens, (u64)aad_len);
	store64(lens + 8, (u64)len);
	poly1305_update(&p, lens, sizeof(lens));
	poly1305_final(&p, tag);
}

int chacha20poly1305_seal(u8 *ct, u8 tag[POLY1305_TAG_BYTES], const u8 *pt, usize len,
			  const u8 *aad, usize aad_len, const u8 key[CHACHA20_KEY_BYTES],
			  const u8 nonce[CHACHA20_NONCE_BYTES])
{
	if (chacha20_xor(ct, pt, len, key, 1, nonce) != 0)
		return -1;
	aead_tag(tag, ct, len, aad, aad_len, key, nonce);
	return 0;
}

int chacha20poly1305_open(u8 *pt, const u8 *ct, usize len, const u8 tag[POLY1305_TAG_BYTES],
			  const u8 *aad, usize aad_len, const u8 key[CHACHA20_KEY_BYTES],
			  const u8 nonce[CHACHA20_NONCE_BYTES])
{
	u8 want[POLY1305_TAG_BYTES];
	bool ok;

	if (too_long(len, 1))
		return -1;
	aead_tag(want, ct, len, aad, aad_len, key, nonce);
	ok = poly1305_tag_equal(want, tag);
	wipe(want, sizeof(want));
	if (!ok)
		return -1;
	return chacha20_xor(pt, ct, len, key, 1, nonce);
}
