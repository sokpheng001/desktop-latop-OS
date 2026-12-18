/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's key store (kernel/keys.c), built for the host with the real random
 * generator and ChaCha20-Poly1305: no keys before the generator is strong; keys are
 * different and their handles never 0; sealed data opens again only with the same key,
 * owner and additional data; another program's handle, a destroyed key's handle and an
 * old handle to a reused slot are all refused; nonces count up and never repeat; a full
 * store refuses more keys; destroying a key and ending its owner wipe its memory; and a
 * sealed message has the layout keys.h describes (checked with chacha20poly1305_open).
 */

/* Our freestanding types first; the host headers then bring their own NULL. */
#include "keys.h"
#include "random.h"
#undef NULL

#include <stdio.h>
#include <string.h>

/* The store and the generator mask interrupts around their state; the host has none. */
unsigned long arch_irq_save(void)
{
	return 0;
}

void arch_irq_restore(unsigned long flags)
{
	(void)flags;
}

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("keys_test: FAILED: %s\n", what);
		failures++;
	}
}

#define OWNER_A 7u
#define OWNER_B 8u
#define MSG	"Data only its owner may read."

static bool all(const u8 *b, usize n, u8 v)
{
	for (usize i = 0; i < n; i++)
		if (b[i] != v)
			return false;
	return true;
}

/* Does needle (n bytes) appear anywhere in hay? */
static bool contains(const u8 *hay, usize hay_len, const void *needle, usize n)
{
	for (usize i = 0; i + n <= hay_len; i++)
		if (memcmp(hay + i, needle, n) == 0)
			return true;
	return false;
}

static void test_weak_generator(void)
{
	u32 h = 123;

	check(keys_new(OWNER_A, &h) == KEYS_EWEAK, "a key made before the generator is strong");
	check(h == 0, "a handle given out with a refused key");
	check(keys_count() == 0, "a key stored by a refused request");
}

static void test_seal_open(void)
{
	static const u8 aad[] = "file 42";
	u8 sealed[sizeof(MSG) + KEYS_SEAL_OVERHEAD], sealed2[sizeof(sealed)];
	u8 out[sizeof(MSG)], key[CHACHA20_KEY_BYTES], key2[CHACHA20_KEY_BYTES];
	u32 a, a2, b;

	check(keys_new(OWNER_A, &a) == 0 && a != 0, "a key for program A");
	check(keys_new(OWNER_A, &a2) == 0 && a2 != 0 && a2 != a, "a second key for program A");
	check(keys_new(OWNER_B, &b) == 0 && b != 0, "a key for program B");
	check(keys_count() == 3, "three keys held");
	check(keys_test_peek(OWNER_A, a, key) && keys_test_peek(OWNER_A, a2, key2) &&
		  memcmp(key, key2, sizeof(key)) != 0 && !all(key, sizeof(key), 0),
	      "two keys equal or zero");

	/* Sealed, then opened again by its owner with the same additional data. */
	check(keys_seal(OWNER_A, a, sealed, (const u8 *)MSG, sizeof(MSG), aad, sizeof(aad)) == 0,
	      "seal refused");
	check(!contains(sealed, sizeof(sealed), MSG, 8), "the data visible in the sealed message");
	memset(out, 0xa5, sizeof(out));
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == 0 &&
		  memcmp(out, MSG, sizeof(MSG)) == 0,
	      "the owner could not open its own message");

	/* The layout keys.h promises: nonce 0 (8 bytes little-endian, 4 zero bytes), then
	 * the ciphertext, then the tag; it opens with the key itself. */
	check(all(sealed, CHACHA20_NONCE_BYTES, 0), "the first message's nonce is not 0");
	check(chacha20poly1305_open(out, sealed + 12, sizeof(MSG), sealed + 12 + sizeof(MSG), aad,
				    sizeof(aad), key, sealed) == 0,
	      "the sealed layout does not open with ChaCha20-Poly1305 itself");

	/* The second message gets nonce 1: the same data seals differently. */
	check(keys_seal(OWNER_A, a, sealed2, (const u8 *)MSG, sizeof(MSG), aad, sizeof(aad)) == 0,
	      "second seal refused");
	check(sealed2[0] == 1 && all(sealed2 + 1, CHACHA20_NONCE_BYTES - 1, 0),
	      "the second message's nonce is not 1");
	check(memcmp(sealed + 12, sealed2 + 12, sizeof(MSG)) != 0, "a nonce used twice");

	/* Refusals: out must stay untouched each time. */
	memset(out, 0xa5, sizeof(out));
	check(keys_open(OWNER_B, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_ENOKEY,
	      "another program used A's handle");
	check(keys_open(OWNER_A, a2, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_EBADMSG,
	      "a message opened with another key");
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad) - 1) ==
		  KEYS_EBADMSG,
	      "a message opened with other additional data");
	sealed[20] ^= 4;
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_EBADMSG,
	      "a changed message opened");
	sealed[20] ^= 4;
	sealed[0] = 1;
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_EBADMSG,
	      "a message opened with a changed nonce");
	sealed[0] = 0;
	check(keys_open(OWNER_A, a, out, sealed, KEYS_SEAL_OVERHEAD - 1, aad, sizeof(aad)) ==
		  KEYS_EBADMSG,
	      "a message shorter than nonce and tag");
	check(keys_open(OWNER_A, 0, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_ENOKEY,
	      "handle 0 accepted");
	check(keys_open(OWNER_A, a + 99, out, sealed, sizeof(sealed), aad, sizeof(aad)) ==
		  KEYS_ENOKEY,
	      "a made-up handle accepted");
	check(keys_open(OWNER_A, 0xffu, out, sealed, sizeof(sealed), aad, sizeof(aad)) ==
		  KEYS_ENOKEY,
	      "a handle past the table accepted");
	check(keys_seal(OWNER_B, a, sealed2, (const u8 *)MSG, sizeof(MSG), aad, sizeof(aad)) ==
		  KEYS_ENOKEY,
	      "another program sealed with A's key");
	check(keys_destroy(OWNER_B, a) == KEYS_ENOKEY, "another program destroyed A's key");
	check(all(out, sizeof(out), 0xa5), "output written for a refused message");

	/* Destroyed: wiped, its handle dead, and the slot's next key gets a new handle. */
	u32 slot = (a & 0xffu) - 1;

	check(keys_destroy(OWNER_A, a) == 0, "the owner could not destroy its key");
	check(keys_test_slot_clear(slot), "a destroyed key's memory not wiped");
	check(keys_destroy(OWNER_A, a) == KEYS_ENOKEY, "a key destroyed twice");
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_ENOKEY,
	      "a destroyed key used");

	u32 again;

	check(keys_new(OWNER_A, &again) == 0 && (again & 0xffu) == (a & 0xffu) && again != a,
	      "a reused slot kept its old handle");
	check(keys_open(OWNER_A, a, out, sealed, sizeof(sealed), aad, sizeof(aad)) == KEYS_ENOKEY,
	      "an old handle reached the slot's new key");

	/* Ending a program wipes all of its keys and only those. */
	check(keys_release_owner(OWNER_A) == 2, "not all of A's keys released");
	check(keys_count() == 1, "B's key released with A's");
	check(keys_test_slot_clear(slot) && keys_test_slot_clear((a2 & 0xffu) - 1),
	      "a released key's memory not wiped");
	check(keys_seal(OWNER_B, b, sealed2, (const u8 *)MSG, sizeof(MSG), NULL, 0) == 0,
	      "B's key lost when A ended");
	/* Empty data still seals to a nonce and a tag, and opens again. */
	check(keys_seal(OWNER_B, b, sealed2, (const u8 *)MSG, 0, aad, sizeof(aad)) == 0 &&
		  keys_open(OWNER_B, b, out, sealed2, KEYS_SEAL_OVERHEAD, aad, sizeof(aad)) == 0,
	      "an empty message");
	check(keys_release_owner(OWNER_B) == 1 && keys_count() == 0, "B's key not released");
}

/* Owners 100, 101, ...: KEYS_PER_OWNER keys each fill the store. */
#define OWNER_N(i) (100u + (i) / KEYS_PER_OWNER)

static void test_full(void)
{
	u32 h[KEYS_MAX], extra = 1;
	bool ok = true;

	/* One owner may hold KEYS_PER_OWNER keys, not more, even with room left. */
	for (u32 i = 0; i < KEYS_PER_OWNER; i++)
		ok = ok && keys_new(OWNER_A, &h[i]) == 0;
	check(ok, "an owner could not hold KEYS_PER_OWNER keys");
	check(keys_new(OWNER_A, &extra) == KEYS_EFULL && extra == 0,
	      "an owner got more than KEYS_PER_OWNER keys");
	check(keys_destroy(OWNER_A, h[3]) == 0 && keys_new(OWNER_A, &h[3]) == 0,
	      "an owner below its limit refused");
	check(keys_release_owner(OWNER_A) == KEYS_PER_OWNER, "release of an owner's keys");

	ok = true;
	for (u32 i = 0; i < KEYS_MAX; i++)
		ok = ok && keys_new(OWNER_N(i), &h[i]) == 0;
	check(ok, "the store did not hold KEYS_MAX keys");
	check(keys_new(OWNER_B, &extra) == KEYS_EFULL && extra == 0, "a key past KEYS_MAX");
	check(keys_destroy(OWNER_N(5), h[5]) == 0 && keys_new(OWNER_B, &extra) == 0,
	      "a freed slot not reused");
	u32 released = 0;

	for (u32 o = 0; o < KEYS_MAX / KEYS_PER_OWNER; o++)
		released += keys_release_owner(100u + o);
	check(released == KEYS_MAX - 1 && keys_release_owner(OWNER_B) == 1,
	      "release of a full store");
	ok = true;
	for (u32 i = 0; i < KEYS_MAX; i++)
		ok = ok && keys_test_slot_clear(i);
	check(ok && keys_count() == 0, "the store not empty and wiped at the end");
}

int main(void)
{
	static const u8 seed[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};

	test_weak_generator();
	random_add(seed, sizeof(seed), 256); /* stands in for the CPU's random instruction */
	test_seal_open();
	test_full();
	if (failures) {
		printf("keys_test: %d failures\n", failures);
		return 1;
	}
	puts("  PASS    keys: handles, owners, sealing, nonces, refusals, wiping");
	return 0;
}
