/*
 * Project: Wyrm OS
 * Date: 2026-12-04
 * Authors: kwan, oda, sokpheng001
 *
 * Boot seeding of the kernel's random number generator (kernel/random.c). Credited
 * entropy comes only from sources an attacker cannot predict: the CPU's random number
 * instruction (RDSEED or RDRAND on x86_64, RNDRRS or RNDR on Armv8.5) and the seed a
 * boot loader passes in the Device Tree's /chosen/rng-seed (QEMU fills it from the
 * host's random source). The seed is wiped from the Device Tree once it is mixed in, so
 * nothing that reads the tree later can learn it. The cycle counter is mixed in too, but
 * credited with nothing.
 */

#include "arch.h"
#include "lib/fdt.h"
#include "lib/kprintf.h"
#include "random.h"

/* Values asked from the CPU: 4 x 64 = 256 bits. */
#define CPU_VALUES 4

void random_init(void *dtb, const char *canary)
{
	const char *cpu = NULL, *weak;
	u32 cpu_bits = 0, dt_bits = 0;
	u64 v;

	/* Never credited: it only makes two weak boots differ. */
	v = arch_random_seed(&weak);
	random_add(&v, sizeof(v), 0);

	for (int i = 0; i < CPU_VALUES; i++) {
		if (!arch_random_strong(&v, &cpu))
			break;
		random_add(&v, sizeof(v), 64);
		cpu_bits += 64;
	}
	v = 0;

	u32 len = 0;
	u8 *seed = dtb ? fdt_chosen_property(dtb, "rng-seed", &len) : NULL;

	if (seed && len) {
		random_add(seed, len, len * 8);
		dt_bits = len * 8;
		for (u32 i = 0; i < len; i++)
			((volatile u8 *)seed)[i] = 0;
	}

	/* One line, with the stack canary's source (kernel/hardening.c), to keep the boot
	 * report short enough for one screen. */
	kprintf("Random: ");
	if (cpu_bits || dt_bits)
		kprintf("%u bits from %s%s%s, keys allowed", random_credited(), cpu_bits ? cpu : "",
			cpu_bits && dt_bits ? " + " : "", dt_bits ? "DT rng-seed" : "");
	else
		kprintf("no strong source, keys refused");
	kprintf("; stack canary from %s\n", canary);
}
