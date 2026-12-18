/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel random number generator: a 256-bit key turned into output by SHAKE256 (FIPS
 * 202), the extendable-output function the post-quantum algorithms are built on.
 *
 *   reseed:   key = SHAKE256("Wyrm OS random add" || key || len || input)[0..32)
 *   generate: s   = SHAKE256("Wyrm OS random out" || key || counter)
 *             key = s[0..32), output = s[32..32+n)
 *
 * The key that produced an output is replaced before the output is returned ("fast key
 * erasure"): if the generator's memory is read later, earlier outputs (keys made from
 * them included) cannot be worked out from it. This is the backtracking resistance of
 * NIST SP 800-90A Rev. 1, 8.6.5. Every input is mixed in with the old key, so a weak
 * input never lowers what the generator already has. Entropy is counted only for
 * sources that are credited by the caller (include/random.h); key requests are refused
 * until RANDOM_STRONG_BITS bits have been credited.
 */

#include "arch.h"
#include "lib/sha3.h"
#include "random.h"

#define KEY_BYTES  32u
/* Credit is counted up to here, so the sum cannot overflow. */
#define CREDIT_MAX (1u << 30)

static const char DOMAIN_ADD[] = "Wyrm OS random add";
static const char DOMAIN_OUT[] = "Wyrm OS random out";

static u8 key[KEY_BYTES];
static u64 counter;
static u32 credited;

static void put64(u8 *p, u64 v)
{
	for (int i = 0; i < 8; i++)
		p[i] = (u8)(v >> (8 * i));
}

static void wipe(void *p, usize n)
{
	volatile u8 *b = p;

	while (n--)
		*b++ = 0;
}

void random_add(const void *data, usize len, u32 bits)
{
	struct sha3_ctx c;
	u8 n[8];
	unsigned long flags = arch_irq_save();

	put64(n, (u64)len);
	shake256_init(&c);
	sha3_absorb(&c, DOMAIN_ADD, sizeof(DOMAIN_ADD) - 1);
	sha3_absorb(&c, key, KEY_BYTES);
	sha3_absorb(&c, n, sizeof(n));
	sha3_absorb(&c, data, len);
	sha3_squeeze(&c, key, KEY_BYTES);
	sha3_wipe(&c);

	if (len < CREDIT_MAX / 8 && bits > len * 8)
		bits = (u32)(len * 8);
	credited = bits >= CREDIT_MAX - credited ? CREDIT_MAX : credited + bits;
	arch_irq_restore(flags);
}

u32 random_credited(void)
{
	return credited;
}

bool random_strong(void)
{
	return credited >= RANDOM_STRONG_BITS;
}

void random_bytes(void *out, usize len)
{
	struct sha3_ctx c;
	u8 n[8];

	if (len > RANDOM_MAX_REQUEST)
		len = RANDOM_MAX_REQUEST;
	unsigned long flags = arch_irq_save();

	put64(n, counter++);
	shake256_init(&c);
	sha3_absorb(&c, DOMAIN_OUT, sizeof(DOMAIN_OUT) - 1);
	sha3_absorb(&c, key, KEY_BYTES);
	sha3_absorb(&c, n, sizeof(n));
	sha3_squeeze(&c, key, KEY_BYTES); /* the next key first: this one is gone */
	sha3_squeeze(&c, out, len);
	sha3_wipe(&c);
	arch_irq_restore(flags);
}

int random_key_bytes(void *out, usize len)
{
	if (!random_strong() || len > RANDOM_MAX_REQUEST) {
		wipe(out, len);
		return -1;
	}
	random_bytes(out, len);
	return 0;
}
