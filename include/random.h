/*
 * Project: OS-001
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel random number generator (kernel/random.c), built on SHAKE256 (FIPS 202), and
 * its boot seeding (kernel/random_seed.c). Everything in the kernel that needs a secret
 * takes it from here; keys only once the generator has a strong seed.
 */

#ifndef OS001_RANDOM_H
#define OS001_RANDOM_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Entropy the generator needs before it gives out key material: 256 bits, the
 * security level of the post-quantum algorithms OS-001 uses (docs/SECURITY.md §7). */
#define RANDOM_STRONG_BITS 256u

/* Most bytes one request may ask for (larger requests are made in pieces). */
#define RANDOM_MAX_REQUEST 65536u

/*
 * Mix len bytes into the generator's key, crediting them with at most bits bits of
 * entropy (never more than 8 per byte). Only sources that cannot be guessed may be
 * credited: the CPU's random number instruction, a seed from the boot loader, a
 * hardware RNG. Anything else (counters, timings) is mixed in with 0 bits.
 */
void random_add(const void *data, usize len, u32 bits);

/* Entropy credited so far (capped at a large value). */
u32 random_credited(void);

/* True once RANDOM_STRONG_BITS bits have been credited. */
bool random_strong(void);

/*
 * Fill out with len random bytes (len at most RANDOM_MAX_REQUEST). Always works, but
 * before the generator is strong the output may be guessable: use it only where that
 * is acceptable, never for keys.
 */
void random_bytes(void *out, usize len);

/* As random_bytes, for keys and other long-term secrets: refused (-1, out zeroed)
 * until the generator is strong. Returns 0 on success. */
int random_key_bytes(void *out, usize len);

/*
 * Seed the generator at boot from every strong source the machine has: the CPU's
 * random number instruction and, given a Device Tree (dtb, or NULL), its
 * /chosen/rng-seed, which is wiped afterwards. Prints one "Random:" line, which also
 * names canary, where the stack canary came from (hardening_init).
 */
void random_init(void *dtb, const char *canary);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_RANDOM_H */
