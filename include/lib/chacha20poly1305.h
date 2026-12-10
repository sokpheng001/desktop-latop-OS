/*
 * Project: OS-001
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * ChaCha20, Poly1305 and the AEAD_CHACHA20_POLY1305 construction (RFC 8439): authenticated
 * encryption with 256-bit keys. Constant time: no branch or memory address depends on a
 * key, the data or a tag.
 */

#ifndef OS001_LIB_CHACHA20POLY1305_H
#define OS001_LIB_CHACHA20POLY1305_H

#include "types.h"

#define CHACHA20_KEY_BYTES   32u
#define CHACHA20_NONCE_BYTES 12u
#define CHACHA20_BLOCK_BYTES 64u
#define POLY1305_KEY_BYTES   32u
#define POLY1305_TAG_BYTES   16u

/*
 * The longest message one key and nonce may encrypt (RFC 8439, 2.8): the 32-bit block
 * counter starts at 1 for the AEAD, so 2^32 - 1 blocks of 64 bytes (about 256 GiB).
 */
#define CHACHA20POLY1305_MAX_BYTES (((u64)0xffffffffu) * CHACHA20_BLOCK_BYTES)

/* Section 2.3: one 64-byte keystream block for a key, block counter and nonce. */
void chacha20_block(u8 out[CHACHA20_BLOCK_BYTES], const u8 key[CHACHA20_KEY_BYTES], u32 counter,
		    const u8 nonce[CHACHA20_NONCE_BYTES]);

/*
 * Section 2.4: out = in XOR the keystream from block `counter` on (out may equal in).
 * Returns 0, or -1 (nothing written) if the message would run the block counter past
 * 2^32 - 1, where the keystream would repeat.
 */
int chacha20_xor(u8 *out, const u8 *in, usize len, const u8 key[CHACHA20_KEY_BYTES], u32 counter,
		 const u8 nonce[CHACHA20_NONCE_BYTES]);

/*
 * Section 2.5: the Poly1305 one-time authenticator, in pieces (init, any number of
 * updates, final) or at once. A key must never authenticate two messages. The state
 * holds key material and is wiped by poly1305_final.
 */
struct poly1305 {
	u32 r[5]; /* the clamped r, in 26-bit limbs */
	u32 h[5]; /* the accumulator, in 26-bit limbs */
	u32 s[4]; /* the key's second half, added at the end */
	u8 buf[16];
	usize used; /* bytes waiting in buf */
};

void poly1305_init(struct poly1305 *p, const u8 key[POLY1305_KEY_BYTES]);
void poly1305_update(struct poly1305 *p, const u8 *m, usize len);
void poly1305_final(struct poly1305 *p, u8 tag[POLY1305_TAG_BYTES]);
void poly1305_mac(u8 tag[POLY1305_TAG_BYTES], const u8 *m, usize len,
		  const u8 key[POLY1305_KEY_BYTES]);

/* Constant-time comparison of two tags: true if equal. */
bool poly1305_tag_equal(const u8 a[POLY1305_TAG_BYTES], const u8 b[POLY1305_TAG_BYTES]);

/*
 * Section 2.8: encrypt len bytes of pt into ct (ct may equal pt) and authenticate them
 * together with aad (additional data, sent in the clear). A nonce must never be used
 * twice with one key. Returns 0, or -1 (nothing written) for a message over
 * CHACHA20POLY1305_MAX_BYTES.
 */
int chacha20poly1305_seal(u8 *ct, u8 tag[POLY1305_TAG_BYTES], const u8 *pt, usize len,
			  const u8 *aad, usize aad_len, const u8 key[CHACHA20_KEY_BYTES],
			  const u8 nonce[CHACHA20_NONCE_BYTES]);

/*
 * The reverse: the tag is checked first, and only a message whose tag is valid is
 * decrypted into pt (pt may equal ct). Returns 0, or -1 for a wrong tag or a message
 * that is too long; pt is then left untouched, so no unauthenticated plaintext escapes.
 */
int chacha20poly1305_open(u8 *pt, const u8 *ct, usize len, const u8 tag[POLY1305_TAG_BYTES],
			  const u8 *aad, usize aad_len, const u8 key[CHACHA20_KEY_BYTES],
			  const u8 nonce[CHACHA20_NONCE_BYTES]);

#endif /* OS001_LIB_CHACHA20POLY1305_H */
