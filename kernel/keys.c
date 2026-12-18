/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's key store (include/keys.h). Keys sit in a fixed table in kernel memory;
 * a handle is the slot number plus a generation count, so a handle to a destroyed key
 * never reaches the key that later takes its slot. The table is changed with interrupts
 * masked (one CPU); the encryption itself runs on a copy of the key made under the mask,
 * which is wiped afterwards.
 */

#include "arch.h"
#include "keys.h"
#include "random.h"

/*
 * A handle: bits 0-7 the slot + 1 (so 0 is never a handle), bits 8-31 the slot's
 * generation, counted up each time the slot gets a new key (2^24 keys per slot before
 * a generation repeats).
 */
#define HANDLE_SLOT_BITS 8u
#define HANDLE_SLOT_MASK 0xffu

struct key_slot {
	u8 key[CHACHA20_KEY_BYTES];
	u64 owner;
	u64 next_nonce; /* messages sealed so far: the next nonce */
	u32 generation;
	bool used;
};

static struct key_slot slots[KEYS_MAX];

static void wipe(void *p, usize n)
{
	volatile u8 *b = p;

	while (n--)
		*b++ = 0;
}

static u32 make_handle(u32 slot, u32 generation)
{
	return generation << HANDLE_SLOT_BITS | (slot + 1);
}

/* The slot owner's handle names, or NULL. Call with interrupts masked. */
static struct key_slot *find(u64 owner, u32 handle)
{
	u32 slot = (handle & HANDLE_SLOT_MASK) - 1;

	if ((handle & HANDLE_SLOT_MASK) == 0 || slot >= KEYS_MAX)
		return NULL;

	struct key_slot *k = &slots[slot];

	if (!k->used || k->owner != owner || make_handle(slot, k->generation) != handle)
		return NULL;
	return k;
}

static void clear(struct key_slot *k)
{
	u32 generation = k->generation;

	wipe(k, sizeof(*k));
	k->generation = generation; /* kept, so old handles stay invalid */
}

int keys_new(u64 owner, u32 *handle)
{
	u8 key[CHACHA20_KEY_BYTES];

	*handle = 0;
	if (random_key_bytes(key, sizeof(key)) != 0)
		return KEYS_EWEAK;

	unsigned long flags = arch_irq_save();
	int rc = KEYS_EFULL;
	u32 held = 0;

	for (u32 i = 0; i < KEYS_MAX; i++)
		held += slots[i].used && slots[i].owner == owner ? 1 : 0;
	for (u32 i = 0; held < KEYS_PER_OWNER && i < KEYS_MAX; i++) {
		struct key_slot *k = &slots[i];

		if (k->used)
			continue;
		k->generation = (k->generation + 1) & (0xffffffffu >> HANDLE_SLOT_BITS);
		for (u32 b = 0; b < sizeof(key); b++)
			k->key[b] = key[b];
		k->owner = owner;
		k->next_nonce = 0;
		k->used = true;
		*handle = make_handle(i, k->generation);
		rc = 0;
		break;
	}
	arch_irq_restore(flags);
	wipe(key, sizeof(key));
	return rc;
}

int keys_destroy(u64 owner, u32 handle)
{
	unsigned long flags = arch_irq_save();
	struct key_slot *k = find(owner, handle);

	if (k)
		clear(k);
	arch_irq_restore(flags);
	return k ? 0 : KEYS_ENOKEY;
}

u32 keys_release_owner(u64 owner)
{
	unsigned long flags = arch_irq_save();
	u32 n = 0;

	for (u32 i = 0; i < KEYS_MAX; i++) {
		if (slots[i].used && slots[i].owner == owner) {
			clear(&slots[i]);
			n++;
		}
	}
	arch_irq_restore(flags);
	return n;
}

u32 keys_count(void)
{
	u32 n = 0;

	for (u32 i = 0; i < KEYS_MAX; i++)
		n += slots[i].used ? 1 : 0;
	return n;
}

/* The nonce for message number n: n as 8 little-endian bytes, then 4 zero bytes. */
static void make_nonce(u8 nonce[CHACHA20_NONCE_BYTES], u64 n)
{
	for (u32 i = 0; i < CHACHA20_NONCE_BYTES; i++)
		nonce[i] = i < 8 ? (u8)(n >> (8 * i)) : 0;
}

int keys_seal(u64 owner, u32 handle, u8 *out, const u8 *data, usize len, const u8 *aad,
	      usize aad_len)
{
	u8 key[CHACHA20_KEY_BYTES];
	u64 n = 0;

	if ((u64)len > CHACHA20POLY1305_MAX_BYTES)
		return KEYS_E2BIG;

	/* Take the key and the next nonce together, so no two messages get one nonce. */
	unsigned long flags = arch_irq_save();
	struct key_slot *k = find(owner, handle);
	int rc = k ? 0 : KEYS_ENOKEY;

	if (k && k->next_nonce == ~(u64)0)
		rc = KEYS_E2BIG; /* 2^64 - 1 messages: the key is used up */
	if (rc == 0) {
		n = k->next_nonce++;
		for (u32 b = 0; b < sizeof(key); b++)
			key[b] = k->key[b];
	}
	arch_irq_restore(flags);
	if (rc != 0)
		return rc;

	make_nonce(out, n);
	rc = chacha20poly1305_seal(out + CHACHA20_NONCE_BYTES, out + CHACHA20_NONCE_BYTES + len,
				   data, len, aad, aad_len, key, out) == 0
		 ? 0
		 : KEYS_E2BIG;
	wipe(key, sizeof(key));
	return rc;
}

int keys_open(u64 owner, u32 handle, u8 *out, const u8 *in, usize in_len, const u8 *aad,
	      usize aad_len)
{
	u8 key[CHACHA20_KEY_BYTES];

	unsigned long flags = arch_irq_save();
	struct key_slot *k = find(owner, handle);

	if (k)
		for (u32 b = 0; b < sizeof(key); b++)
			key[b] = k->key[b];
	arch_irq_restore(flags);
	if (!k)
		return KEYS_ENOKEY;
	if (in_len < KEYS_SEAL_OVERHEAD) {
		wipe(key, sizeof(key));
		return KEYS_EBADMSG;
	}

	usize len = in_len - KEYS_SEAL_OVERHEAD;
	int rc = chacha20poly1305_open(out, in + CHACHA20_NONCE_BYTES, len,
				       in + CHACHA20_NONCE_BYTES + len, aad, aad_len, key, in);

	wipe(key, sizeof(key));
	return rc == 0 ? 0 : KEYS_EBADMSG;
}

#ifdef KEYS_TEST
bool keys_test_peek(u64 owner, u32 handle, u8 key[CHACHA20_KEY_BYTES])
{
	struct key_slot *k = find(owner, handle);

	if (k)
		for (u32 b = 0; b < CHACHA20_KEY_BYTES; b++)
			key[b] = k->key[b];
	return k != NULL;
}

bool keys_test_slot_clear(u32 slot)
{
	const struct key_slot *k = &slots[slot];
	u8 any = 0;

	for (u32 b = 0; b < CHACHA20_KEY_BYTES; b++)
		any |= k->key[b];
	return !k->used && any == 0 && k->owner == 0 && k->next_nonce == 0;
}
#endif
