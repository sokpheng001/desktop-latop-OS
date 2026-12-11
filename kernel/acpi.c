/*
 * Project: OS-001
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI tables on 64-bit ARM machines with UEFI firmware (ACPI Specification 6.5,
 * chapter 5), read through lib/acpi.c. The firmware places them in RAM (ACPI reclaim or
 * NVS memory in the UEFI memory map), which the kernel maps; a table outside RAM would
 * be unmapped, so it is refused before it is read.
 */

#include "acpi.h"
#include "lib/acpi.h"
#include "lib/kprintf.h"
#include "mem.h"

/* Most table signatures listed on the report line. */
#define ACPI_REPORT_MAX 16u

static struct acpi_root root;

static bool in_ram(u64 addr, u64 len)
{
	return mem_in_ram(addr, len);
}

bool acpi_tables_init(void)
{
	const struct boot_info *bi = mem_boot_info();
	const char *why;

	if (!bi || !bi->acpi_rsdp)
		return false;
	if (!acpi_root_init(bi->acpi_rsdp, in_ram, &root, &why)) {
		kprintf("ACPI:   not used (%s)\n", why);
		return false;
	}
	kprintf("ACPI:   revision %u, OEM %s, %u tables:", root.revision, root.oem_id, root.count);
	for (u32 i = 0; i < root.count && i < ACPI_REPORT_MAX; i++) {
		const struct acpi_sdt_header *t = acpi_table(&root, i);
		char sig[5] = {0};

		if (!t) {
			kprintf(" (bad)");
			continue;
		}
		for (int k = 0; k < 4; k++)
			sig[k] = (t->signature[k] >= 0x20 && t->signature[k] < 0x7f)
				     ? t->signature[k]
				     : '?';
		kprintf(" %s", sig);
	}
	kprintf(root.count > ACPI_REPORT_MAX ? " ...\n" : "\n");
	return true;
}
