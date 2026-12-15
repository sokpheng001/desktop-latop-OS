/*
 * Project: OS-001
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The OS-001 UEFI loader for AArch64 (\EFI\BOOT\BOOTAA64.EFI). It reports itself, the
 * UEFI version and firmware, the free memory in the firmware's memory map, and where the
 * firmware's ACPI and device tree tables are (UEFI 2.10, 4.6), on the firmware's text
 * console, which UEFI firmware for ARM machines sends to the serial port. Then it reads
 * \OS001\KERNEL.ELF, checks its signature \OS001\KERNEL.SIG and places its segments at
 * their physical addresses (kload.c, shared with the PC's loader). Given a device tree by
 * the firmware, it leaves the firmware (ExitBootServices), turns the MMU and caches off
 * and starts the kernel at the EL the firmware ran it in, as the arm64 boot protocol the
 * kernel follows expects (x0: the device tree), with the UEFI memory map in a struct
 * boot_info (x1). Without one (ACPI only), x0 is 0 and the kernel finds the ACPI tables
 * through the boot_info (docs/ROADMAP.md, Phase 9).
 */

#include "kload.h"
#include "version.h"

/* Room for the firmware's memory map (descriptors are about 48 bytes each). */
#define MEMORY_MAP_SIZE 16384u

static u8 memory_map[MEMORY_MAP_SIZE] __attribute__((aligned(16)));

/* What the kernel is handed in x1 (include/boot_info.h). */
static struct boot_info boot_info;
static struct efi_system_table *sys;

/* An ASCII string on the firmware's text console (converted to UCS-2, "\n" as CR LF). */
static void puts_console(const char *s)
{
	efi_char16 buf[128];
	u32 n = 0;

	while (*s) {
		if (n >= 124) {
			buf[n] = 0;
			sys->con_out->output_string(sys->con_out, buf);
			n = 0;
		}
		if (*s == '\n')
			buf[n++] = '\r';
		buf[n++] = (efi_char16)*s++;
	}
	buf[n] = 0;
	sys->con_out->output_string(sys->con_out, buf);
}

/* Shared code (kload.c) prints here: the firmware's console. */
void loader_puts(const char *s)
{
	puts_console(s);
}

/* After loader_fail's line on the console: stop (the line is already on the screen). */
void loader_halt(struct efi_system_table *st, const char *why)
{
	(void)st;
	(void)why;
	for (;;)
		__asm__ volatile("wfi");
}

/* A firmware string (UCS-2), ASCII characters only (others as '?'). */
static void put_ucs2(const efi_char16 *s)
{
	char buf[2] = {0, 0};

	for (; s && *s; s++) {
		buf[0] = *s < 0x80 ? (char)*s : '?';
		puts_console(buf);
	}
}

static bool guid_equal(const struct efi_guid *a, const struct efi_guid *b)
{
	const u8 *x = (const u8 *)a, *y = (const u8 *)b;

	for (usize i = 0; i < sizeof(*a); i++)
		if (x[i] != y[i])
			return false;
	return true;
}

/* The configuration table entry with this GUID (4.6), or NULL. */
static const void *find_table(const struct efi_guid *guid)
{
	for (u64 i = 0; i < sys->number_of_table_entries; i++)
		if (guid_equal(&sys->configuration_table[i].vendor_guid, guid))
			return sys->configuration_table[i].vendor_table;
	return NULL;
}

/* Free memory in the firmware's map (GetMemoryMap, 7.2), in MiB; 0 if it cannot be read. */
static u64 free_mib(void)
{
	u64 size = sizeof(memory_map), key, desc_size, pages = 0;
	u32 desc_version;

	if (sys->boot_services->get_memory_map(&size, (struct efi_memory_descriptor *)memory_map,
					       &key, &desc_size, &desc_version) != EFI_SUCCESS ||
	    desc_size < sizeof(struct efi_memory_descriptor))
		return 0;
	for (u64 off = 0; off + desc_size <= size; off += desc_size) {
		const struct efi_memory_descriptor *d = (const void *)(memory_map + off);

		if (d->type == EFI_CONVENTIONAL_MEMORY)
			pages += d->number_of_pages;
	}
	return pages * EFI_PAGE_SIZE >> 20;
}

/* A flattened device tree's size: its header's totalsize, big-endian (DT spec 5.2). */
static u64 fdt_size(const u8 *fdt)
{
	return (u64)fdt[4] << 24 | (u64)fdt[5] << 16 | (u64)fdt[6] << 8 | fdt[7];
}

/*
 * Write [start, end) back from the data caches to memory (DC CIVAC, Arm ARM D7.5.9), so
 * the kernel and the device tree are in memory once the caches are off.
 */
static void clean_to_poc(u64 start, u64 end)
{
	u64 ctr;

	__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));

	u64 line = 4ull << ((ctr >> 16) & 0xf); /* CTR_EL0.DminLine: log2 of words */

	for (u64 a = start & ~(line - 1); a < end; a += line)
		__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
}

/*
 * Turn the MMU and caches off at the current EL (SCTLR_ELx.M, C and I, at EL1 or EL2:
 * UEFI's identity mapping means the next instruction is at the same address either way),
 * invalidate the instruction cache and TLBs, and branch to the kernel with x0 = fdt and
 * x1 = bi (the boot_info). Only registers are used once the caches are off.
 */
static void __attribute__((noreturn)) start_kernel(u64 entry, u64 fdt, u64 bi)
{
	__asm__ volatile("msr daifset, #0xf\n"
			 "mov x9, %0\n"
			 "mov x10, %1\n"
			 "mov x12, %2\n"
			 "mrs x11, CurrentEL\n"
			 "cmp x11, #8\n" /* EL2 (CurrentEL bits [3:2] = 2) */
			 "b.eq 1f\n"
			 "mrs x11, sctlr_el1\n"
			 "bic x11, x11, #1\n"	      /* M: MMU */
			 "bic x11, x11, #(1 << 2)\n"  /* C: data cache */
			 "bic x11, x11, #(1 << 12)\n" /* I: instruction cache */
			 "msr sctlr_el1, x11\n"
			 "b 2f\n"
			 "1: mrs x11, sctlr_el2\n"
			 "bic x11, x11, #1\n"
			 "bic x11, x11, #(1 << 2)\n"
			 "bic x11, x11, #(1 << 12)\n"
			 "msr sctlr_el2, x11\n"
			 "2: isb\n"
			 "ic iallu\n"
			 "tlbi vmalle1\n"
			 "dsb sy\n"
			 "isb\n"
			 "mov x0, x10\n"
			 "mov x1, x12\n"
			 "mov x2, xzr\n"
			 "mov x3, xzr\n"
			 "br x9\n"
			 :
			 : "r"(entry), "r"(fdt), "r"(bi)
			 : "x0", "x1", "x2", "x3", "x9", "x10", "x11", "x12", "memory");
	__builtin_unreachable();
}

efi_status efi_main(efi_handle image, struct efi_system_table *st)
{
	static const struct efi_guid acpi20 = EFI_ACPI_20_TABLE_GUID;
	static const struct efi_guid dtb = EFI_DTB_TABLE_GUID;

	sys = st;
	/* The firmware resets the machine after 5 minutes unless the watchdog is stopped
	 * (7.5, SetWatchdogTimer). */
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);

	puts_console("\n" OS001_NAME " UEFI loader " OS001_VERSION " (AArch64)\n");
	puts_console("UEFI:   ");
	loader_put_dec(st->hdr.revision >> 16);
	puts_console(".");
	loader_put_dec((st->hdr.revision & 0xffffu) / 10);
	puts_console(", firmware ");
	put_ucs2(st->firmware_vendor);
	puts_console("\nMemory: ");
	loader_put_dec(free_mib());
	puts_console(" MiB free in the firmware's memory map\n");

	const void *rsdp = find_table(&acpi20);
	const void *fdt = find_table(&dtb);

	puts_console("Tables: ACPI ");
	if (rsdp)
		loader_put_hex((u64)(uptr)rsdp);
	else
		puts_console("none");
	puts_console(", device tree ");
	if (fdt)
		loader_put_hex((u64)(uptr)fdt);
	else
		puts_console("none");
	puts_console("\n");

	/* The screen, the boot partition and the ACPI root pointer go to the kernel too
	 * (include/boot_info.h). */
	kload_find_screen(st, &boot_info);
	kload_find_boot_partition(image, st, &boot_info);
	boot_info.acpi_rsdp = (u64)(uptr)rsdp;
	if (boot_info.fb.format != BOOT_FB_NONE) {
		puts_console("Loader: screen ");
		loader_put_dec(boot_info.fb.width);
		puts_console("x");
		loader_put_dec(boot_info.fb.height);
		puts_console(" at ");
		loader_put_hex(boot_info.fb.base);
		puts_console(" (GOP)\n");
	} else {
		puts_console("Loader: no screen with a linear framebuffer from the firmware\n");
	}

	u8 *file;
	u64 lo, hi;
	u64 size = kload_read_kernel(image, st, &file);

	u64 entry = kload_elf(st, file, size, ELF_MACHINE_AARCH64, &lo, &hi);

	if (!fdt && !rsdp)
		loader_fail(st, "neither a device tree nor ACPI tables from the firmware");
	/* With both, the device tree: the kernel cannot use ACPI alone yet (Phase 9). */
	puts_console(fdt ? "Loader: leaving UEFI, starting the kernel with the device tree\n"
			 : "Loader: leaving UEFI, starting the kernel with the ACPI tables\n");

	/*
	 * Leave the firmware (7.4, ExitBootServices). It needs the key of the current memory
	 * map; nothing may allocate between reading the map and exiting, and if the key is
	 * stale the map is read again once. No firmware service may be called afterwards.
	 */
	efi_status s = EFI_INVALID_PARAMETER;
	u64 map_size = 0, key, desc_size = 0;

	for (int tries = 0; tries < 2 && s != EFI_SUCCESS; tries++) {
		u32 desc_version;

		map_size = sizeof(memory_map);

		if (st->boot_services->get_memory_map(
			&map_size, (struct efi_memory_descriptor *)memory_map, &key, &desc_size,
			&desc_version) != EFI_SUCCESS)
			loader_fail(st, "cannot read the memory map");
		s = st->boot_services->exit_boot_services(image, key);
	}
	if (s != EFI_SUCCESS)
		loader_fail(st, "the firmware would not hand over the machine");

	/*
	 * The kernel's memory map: firmware services are gone, but the map read for
	 * ExitBootServices is the final one (7.4). boot_info lies in the loader's own
	 * memory, which the kernel keeps.
	 */
	kload_regions(&boot_info, memory_map, map_size, desc_size);
	boot_info.kernel_base = lo;
	boot_info.kernel_end = hi;
	boot_info.magic = BOOT_INFO_MAGIC;

	clean_to_poc((u64)(uptr)&boot_info, (u64)(uptr)&boot_info + sizeof(boot_info));
	clean_to_poc(lo, hi);
	if (fdt)
		clean_to_poc((u64)(uptr)fdt, (u64)(uptr)fdt + fdt_size(fdt));
	start_kernel(entry, (u64)(uptr)fdt, (u64)(uptr)&boot_info);
}
