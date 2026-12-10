/*
 * Project: OS-001
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's key store: 256-bit keys that never leave the kernel. A key is made from
 * the kernel random number generator and named by a handle; only the program that owns
 * it (its pid) can use it, to seal (encrypt and authenticate) and open data with
 * ChaCha20-Poly1305. Nobody can read a key back. Keys are wiped when destroyed and when
 * their owner ends (keys_release_owner).
 */

#ifndef OS001_KEYS_H
#define OS001_KEYS_H

#include "lib/chacha20poly1305.h"
#include "types.h"

/* Keys held at once, by all programs together, and by any one owner (so one program
 * cannot take every slot). */
#define KEYS_MAX       32u
#define KEYS_PER_OWNER 8u

/*
 * A sealed message: the nonce, the ciphertext (as long as the data), then the tag.
 * The store picks every nonce itself from a counter per key, so one key never uses a
 * nonce twice (RFC 8439, 2.8 requires it); callers cannot pass one.
 */
#define KEYS_SEAL_OVERHEAD (CHACHA20_NONCE_BYTES + POLY1305_TAG_BYTES)

/* Errors (negative return values). */
#define KEYS_ENOKEY  (-1) /* no such key, or not the caller's */
#define KEYS_EFULL   (-2) /* the store is full */
#define KEYS_EWEAK   (-3) /* the random generator is not strong yet: no keys */
#define KEYS_EBADMSG (-4) /* a sealed message that is damaged, changed or not ours */
#define KEYS_E2BIG   (-5) /* data too long, or the key's nonces are used up */

/*
 * Make a key for owner (a program's pid) and store its handle (never 0) in *handle.
 * Returns 0, KEYS_EWEAK, or KEYS_EFULL (the store is full, or owner already holds
 * KEYS_PER_OWNER keys).
 */
int keys_new(u64 owner, u32 *handle);

/* Wipe and free one of owner's keys. Returns 0 or KEYS_ENOKEY. */
int keys_destroy(u64 owner, u32 handle);

/* Wipe and free every key owner holds (when it ends). Returns how many there were. */
u32 keys_release_owner(u64 owner);

/*
 * Seal len bytes of data with additional data aad (authenticated, not encrypted, not
 * stored) into out, which must hold len + KEYS_SEAL_OVERHEAD bytes and must not overlap
 * data. Returns 0, KEYS_ENOKEY or KEYS_E2BIG.
 */
int keys_seal(u64 owner, u32 handle, u8 *out, const u8 *data, usize len, const u8 *aad,
	      usize aad_len);

/*
 * Open a sealed message of in_len bytes into out (in_len - KEYS_SEAL_OVERHEAD bytes,
 * not overlapping in), with the same aad it was sealed with. Out is written only if the
 * message is genuine. Returns 0, KEYS_ENOKEY or KEYS_EBADMSG.
 */
int keys_open(u64 owner, u32 handle, u8 *out, const u8 *in, usize in_len, const u8 *aad,
	      usize aad_len);

/* Keys held now, by everyone. */
u32 keys_count(void);

#ifdef KEYS_TEST
/* Host tests only: a copy of a key, and whether a slot's memory is all zeros. */
bool keys_test_peek(u64 owner, u32 handle, u8 key[CHACHA20_KEY_BYTES]);
bool keys_test_slot_clear(u32 slot);
#endif

#endif /* OS001_KEYS_H */
