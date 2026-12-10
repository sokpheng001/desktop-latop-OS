/*
 * Project: OS-001
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The OS-001 UEFI loader for AArch64 (\EFI\BOOT\BOOTAA64.EFI), part 1: it reports itself,
 * the UEFI version and firmware, the free memory in the firmware's memory map, and where
 * the firmware's ACPI and device tree tables are (UEFI 2.10, 4.6), on the firmware's text
 * console, which UEFI firmware for ARM machines sends to the serial port. Loading the
 * kernel follows (docs/ROADMAP.md, Phase 9); until then it stops here.
 */

#include "efi.h"
#include "version.h"

/* Room for the firmware's memory map (descriptors are about 48 bytes each). */
#define MEMORY_MAP_SIZE 16384u

static u8 memory_map[MEMORY_MAP_SIZE] __attribute__((aligned(16)));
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

static void put_dec(u64 v)
{
	char buf[21];
	int n = 20;

	buf[n] = '\0';
	do
		buf[--n] = (char)('0' + v % 10);
	while ((v /= 10) != 0);
	puts_console(buf + n);
}

static void put_hex(u64 v)
{
	char buf[19] = "0x";

	for (int i = 0; i < 16; i++)
		buf[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 0xfu];
	buf[18] = '\0';
	puts_console(buf);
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

efi_status efi_main(efi_handle image, struct efi_system_table *st)
{
	static const struct efi_guid acpi20 = EFI_ACPI_20_TABLE_GUID;
	static const struct efi_guid dtb = EFI_DTB_TABLE_GUID;

	(void)image;
	sys = st;
	/* The firmware resets the machine after 5 minutes unless the watchdog is stopped
	 * (7.5, SetWatchdogTimer). */
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);

	puts_console("\n" OS001_NAME " UEFI loader " OS001_VERSION " (AArch64)\n");
	puts_console("UEFI:   ");
	put_dec(st->hdr.revision >> 16);
	puts_console(".");
	put_dec((st->hdr.revision & 0xffffu) / 10);
	puts_console(", firmware ");
	put_ucs2(st->firmware_vendor);
	puts_console("\nMemory: ");
	put_dec(free_mib());
	puts_console(" MiB free in the firmware's memory map\n");

	const void *rsdp = find_table(&acpi20);
	const void *fdt = find_table(&dtb);

	puts_console("Tables: ACPI ");
	if (rsdp)
		put_hex((u64)(uptr)rsdp);
	else
		puts_console("none");
	puts_console(", device tree ");
	if (fdt)
		put_hex((u64)(uptr)fdt);
	else
		puts_console("none");
	puts_console("\nLoader: loading the kernel on AArch64 is not written yet, stopping\n");
	for (;;)
		__asm__ volatile("wfi");
}
