/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Stack canary. With -fstack-protector-strong the compiler puts a copy of
 * __stack_chk_guard between a function's local arrays and its saved return address, and
 * checks it before returning; a buffer overflow that reaches the return address has to
 * overwrite the copy first, and is caught (Cowan et al., "StackGuard: Automatic Adaptive
 * Detection and Prevention of Buffer-Overflow Attacks", USENIX Security 1998). The value
 * is chosen at boot so an attacker cannot know it, and its lowest byte is 0, so an
 * overflow through a string copy cannot write it back (a "terminator" canary).
 */

#include "arch.h"
#include "compiler.h"
#include "hardening.h"
#include "lib/kprintf.h"

/* Read by every protected function; the compiler's name for it. */
uptr __stack_chk_guard;

void __stack_chk_fail(void) ATTR_NORETURN;

/* splitmix64's output step (Steele, Lea and Flood, "Fast Splittable Pseudorandom Number
 * Generators", OOPSLA 2014): spreads a counter's few changing bits over all 64. */
static u64 mix(u64 x)
{
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ul;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebul;
	return x ^ (x >> 31);
}

ATTR_NO_STACK_PROTECTOR const char *hardening_init(void)
{
	const char *source;
	u64 v = mix(arch_random_seed(&source));

	/* Lowest byte 0; never all zero above it, so the canary is never just 0. */
	v &= ~(u64)0xff;
	if (v == 0)
		v = 0x5a5a5a5a5a5a5a00ul;
	__stack_chk_guard = (uptr)v;
	return source;
}

/* Called by a protected function whose canary was overwritten: its stack is corrupt,
 * so it must not return. */
ATTR_NO_STACK_PROTECTOR void __stack_chk_fail(void)
{
	kprintf("\n*** Stack smashing detected: a buffer overflow overwrote the stack canary\n");
	kprintf("*** System halted.\n");
	arch_halt();
}
