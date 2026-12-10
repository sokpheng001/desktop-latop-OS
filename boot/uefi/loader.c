/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The OS-001 UEFI loader for x86_64 PCs (\EFI\BOOT\BOOTX64.EFI). It reports itself on
 * the first serial port (COM1) and the firmware's screen console, reads the kernel
 * \OS001\KERNEL.ELF from the disk it was started from, checks its signature
 * \OS001\KERNEL.SIG (SLH-DSA, FIPS 205) against the public key built into the loader and
 * refuses a kernel without a valid one, places the kernel's segments at
 * the physical addresses it was linked for, notes the screen, leaves the firmware
 * (ExitBootServices) and jumps to the kernel with a struct boot_info. UEFI's identity
 * mapping of memory stays in place, so the kernel runs at its physical addresses.
 */

#include "arch/x86_64/boot_info.h"
#include "arch/x86_64/devpath.h"
#include "drivers/uart16550.h"
#include "efi.h"
#include "kernel_sig.h"
#include "version.h"

#define COM1 UART16550_COM1

/* Where the kernel is, on the disk the loader came from (UCS-2, '\' separated). */
#define KERNEL_PATH	  u"\\OS001\\KERNEL.ELF"
#define KERNEL_PATH_ASCII "\\OS001\\KERNEL.ELF"
#define SIG_PATH	  u"\\OS001\\KERNEL.SIG"
#define SIG_PATH_ASCII	  "\\OS001\\KERNEL.SIG"

/* The kernel file is read whole into a buffer of this many pages (4 MiB). */
#define KERNEL_FILE_PAGES 1024u
/* The signature file: exactly one SLH-DSA-SHAKE-256s signature (29792 bytes, 8 pages). */
#define SIG_FILE_PAGES	  ((SLHDSA_SIG_BYTES + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE)

/*
 * ELF64 (System V ABI, "ELF-64 Object File Format" 1.5): the file header and the
 * program headers the loader needs.
 */
struct elf64_header {
	u8 ident[16];
	u16 type;
	u16 machine;
	u32 version;
	u64 entry;
	u64 phoff; /* program header table offset */
	u64 shoff;
	u32 flags;
	u16 ehsize;
	u16 phentsize;
	u16 phnum;
	u16 shentsize;
	u16 shnum;
	u16 shstrndx;
};

struct elf64_phdr {
	u32 type;
	u32 flags;
	u64 offset; /* in the file */
	u64 vaddr;
	u64 paddr; /* where the segment goes in physical memory */
	u64 filesz;
	u64 memsz; /* filesz bytes from the file, then zeros */
	u64 align;
};

#define ELF_CLASS_64	   2u
#define ELF_DATA_LSB	   1u
#define ELF_TYPE_EXEC	   2u
#define ELF_MACHINE_X86_64 62u
#define ELF_PT_LOAD	   1u

static void serial_putc(char c)
{
	if (c == '\n')
		uart16550_putc(COM1, '\r');
	uart16550_putc(COM1, c);
}

static void puts_serial(const char *s)
{
	while (*s)
		serial_putc(*s++);
}

static void put_dec(u64 v)
{
	char buf[21];
	int n = 0;

	do
		buf[n++] = (char)('0' + v % 10);
	while ((v /= 10) != 0);
	while (n)
		serial_putc(buf[--n]);
}

static void put_hex(u64 v)
{
	puts_serial("0x");
	for (int shift = 60; shift >= 0; shift -= 4)
		serial_putc("0123456789abcdef"[(v >> shift) & 0xfu]);
}

/* A UCS-2 firmware string, ASCII characters only (others as '?'). */
static void put_ucs2(const efi_char16 *s)
{
	for (; s && *s; s++)
		serial_putc(*s < 0x80 ? (char)*s : '?');
}

/* An ASCII string on the firmware's text console (converted to UCS-2). */
static void puts_console(struct efi_system_table *st, const char *s)
{
	efi_char16 buf[128];
	u32 n = 0;

	while (*s && n < 126) {
		if (*s == '\n')
			buf[n++] = '\r';
		buf[n++] = (efi_char16)*s++;
	}
	buf[n] = 0;
	st->con_out->output_string(st->con_out, buf);
}

/* Stop with a message on both consoles (the firmware is still running). */
static void __attribute__((noreturn)) fail(struct efi_system_table *st, const char *why)
{
	puts_serial("Loader: ");
	puts_serial(why);
	puts_serial(", halting\n");
	puts_console(st, "OS-001 loader: ");
	puts_console(st, why);
	puts_console(st, "\n");
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);
	for (;;)
		__asm__ volatile("cli; hlt");
}

static void copy(void *dst, const void *src, u64 n)
{
	u8 *d = dst;
	const u8 *s = src;

	while (n--)
		*d++ = *s++;
}

static void zero(void *dst, u64 n)
{
	u8 *d = dst;

	while (n--)
		*d++ = 0;
}

/* The root folder of the disk the loader was read from. */
static struct efi_file *open_boot_disk(efi_handle image, struct efi_system_table *st)
{
	static const struct efi_guid loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	static const struct efi_guid fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
	struct efi_boot_services *bs = st->boot_services;
	struct efi_loaded_image *li;
	struct efi_simple_file_system *fs;
	struct efi_file *root;

	if (bs->handle_protocol(image, &loaded_image_guid, (void **)&li) != EFI_SUCCESS ||
	    bs->handle_protocol(li->device_handle, &fs_guid, (void **)&fs) != EFI_SUCCESS ||
	    fs->open_volume(fs, &root) != EFI_SUCCESS)
		fail(st, "cannot open the boot disk");
	return root;
}

/*
 * Read a file whole into freshly allocated pages; returns its size. A file that fills
 * the buffer is too big (one read of the whole buffer). Missing or unreadable: stops
 * with the message why.
 */
static u64 read_file(struct efi_system_table *st, struct efi_file *root, const efi_char16 *path,
		     u64 pages, u8 **out, const char *why)
{
	struct efi_file *file;
	u64 buf, size = pages * EFI_PAGE_SIZE;

	if (root->open(root, &file, path, EFI_FILE_MODE_READ, 0) != EFI_SUCCESS)
		fail(st, why);
	if (st->boot_services->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages,
					      &buf) != EFI_SUCCESS)
		fail(st, "out of memory for the boot files");
	if (file->read(file, &size, (void *)buf) != EFI_SUCCESS || size == 0 ||
	    size == pages * EFI_PAGE_SIZE)
		fail(st, why);
	file->close(file);
	*out = (u8 *)buf;
	return size;
}

/*
 * The kernel and its signature. The signature is checked over the whole file before any
 * of the file is parsed, so an ELF header made by an attacker never reaches load_elf
 * (FIPS 205, Algorithm 24: pure SLH-DSA with the context KERNEL_SIG_CONTEXT).
 */
static u64 read_kernel(efi_handle image, struct efi_system_table *st, u8 **out)
{
	struct efi_file *root = open_boot_disk(image, st);
	u8 *sig;
	u64 size = read_file(st, root, KERNEL_PATH, KERNEL_FILE_PAGES, out,
			     "cannot read the kernel " KERNEL_PATH_ASCII
			     " (missing, empty or over 4 MiB)");
	u64 sig_size =
	    read_file(st, root, SIG_PATH, SIG_FILE_PAGES, &sig,
		      "no kernel signature " SIG_PATH_ASCII " (refusing an unsigned kernel)");

	root->close(root);
	if (!slhdsa_verify(*out, size, sig, sig_size, (const u8 *)KERNEL_SIG_CONTEXT,
			   sizeof(KERNEL_SIG_CONTEXT) - 1, kernel_sig_pubkey))
		fail(st, "the kernel's signature is not valid (refusing a changed kernel)");
	/* The start of PK.root names the key, so a boot report shows which key it trusted. */
	puts_serial("Loader: kernel signature OK (SLH-DSA-SHAKE-256s, key ");
	for (u32 i = 0; i < 8; i++) {
		serial_putc("0123456789abcdef"[kernel_sig_pubkey[SLHDSA_N + i] >> 4]);
		serial_putc("0123456789abcdef"[kernel_sig_pubkey[SLHDSA_N + i] & 0xf]);
	}
	puts_serial("...)\n");
	return size;
}

/*
 * The GPT partition the loader was read from, from its device's path (UEFI 2.10, 10.3.5.1),
 * so the kernel can use the same volume. Not known when booted from a disk without a GPT.
 */
static void find_boot_partition(efi_handle image, struct efi_system_table *st, struct boot_info *bi)
{
	static const struct efi_guid loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	static const struct efi_guid path_guid = EFI_DEVICE_PATH_PROTOCOL_GUID;
	struct efi_boot_services *bs = st->boot_services;
	struct efi_loaded_image *li;
	const u8 *path;

	if (bs->handle_protocol(image, &loaded_image_guid, (void **)&li) != EFI_SUCCESS ||
	    bs->handle_protocol(li->device_handle, &path_guid, (void **)&path) != EFI_SUCCESS ||
	    !devpath_gpt_partition(path, DEVPATH_MAX_BYTES, bi->boot_part_guid)) {
		puts_serial("Loader: not booted from a GPT partition\n");
		return;
	}
	bi->boot_part_known = 1;
	puts_serial("Loader: booted from GPT partition ");
	for (u32 i = 0; i < 16; i++) {
		serial_putc("0123456789abcdef"[bi->boot_part_guid[i] >> 4]);
		serial_putc("0123456789abcdef"[bi->boot_part_guid[i] & 0xf]);
	}
	puts_serial("\n");
}

/*
 * Check the ELF headers, take the pages covering every loadable segment from the
 * firmware at exactly their physical addresses, and copy the segments there. Returns
 * the entry point and records the range the kernel occupies.
 */
static u64 load_elf(struct efi_system_table *st, const u8 *file, u64 size, struct boot_info *bi)
{
	const struct elf64_header *eh = (const void *)file;
	u64 lo = ~0ull, hi = 0;

	if (size < sizeof(*eh) || eh->ident[0] != 0x7f || eh->ident[1] != 'E' ||
	    eh->ident[2] != 'L' || eh->ident[3] != 'F' || eh->ident[4] != ELF_CLASS_64 ||
	    eh->ident[5] != ELF_DATA_LSB || eh->type != ELF_TYPE_EXEC ||
	    eh->machine != ELF_MACHINE_X86_64 || eh->phentsize != sizeof(struct elf64_phdr) ||
	    eh->phoff > size || (u64)eh->phnum * sizeof(struct elf64_phdr) > size - eh->phoff)
		fail(st, "the kernel is not an x86_64 ELF executable");

	const struct elf64_phdr *ph = (const void *)(file + eh->phoff);

	/* First pass: check every segment and find the range they cover. */
	for (u16 i = 0; i < eh->phnum; i++) {
		if (ph[i].type != ELF_PT_LOAD || ph[i].memsz == 0)
			continue;
		if (ph[i].filesz > ph[i].memsz || ph[i].offset > size ||
		    ph[i].filesz > size - ph[i].offset || ph[i].paddr + ph[i].memsz < ph[i].paddr)
			fail(st, "a kernel segment lies outside the file or memory");

		u64 start = ph[i].paddr & ~(EFI_PAGE_SIZE - 1);
		u64 end = (ph[i].paddr + ph[i].memsz + EFI_PAGE_SIZE - 1) & ~(EFI_PAGE_SIZE - 1);

		lo = start < lo ? start : lo;
		hi = end > hi ? end : hi;
	}
	if (hi == 0 || eh->entry < lo || eh->entry >= hi)
		fail(st, "the kernel has no code at its entry point");

	u64 at = lo;

	if (st->boot_services->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
					      (hi - lo) / EFI_PAGE_SIZE, &at) != EFI_SUCCESS)
		fail(st, "the kernel's memory is not free");

	/* Second pass: copy each segment, then the zeros after its file part (.bss). */
	for (u16 i = 0; i < eh->phnum; i++) {
		if (ph[i].type != ELF_PT_LOAD || ph[i].memsz == 0)
			continue;
		copy((void *)ph[i].paddr, file + ph[i].offset, ph[i].filesz);
		zero((void *)(ph[i].paddr + ph[i].filesz), ph[i].memsz - ph[i].filesz);
	}
	bi->kernel_base = lo;
	bi->kernel_end = hi;
	return eh->entry;
}

/* The screen the firmware set up, if it has a linear 32-bit framebuffer. */
static void find_screen(struct efi_system_table *st, struct boot_info *bi)
{
	static const struct efi_guid gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
	struct efi_graphics_output *gop;

	bi->fb.format = BOOT_FB_NONE;
	if (st->boot_services->locate_protocol(&gop_guid, NULL, (void **)&gop) != EFI_SUCCESS ||
	    !gop->mode || !gop->mode->info)
		return;

	const struct efi_gop_mode_info *info = gop->mode->info;

	if (info->pixel_format == EFI_PIXEL_BGR_RESERVED_8BIT)
		bi->fb.format = BOOT_FB_XRGB8888;
	else if (info->pixel_format == EFI_PIXEL_RGB_RESERVED_8BIT)
		bi->fb.format = BOOT_FB_XBGR8888;
	else
		return; /* only a bitmask format or no framebuffer at all (Blt only) */
	bi->fb.base = gop->mode->frame_buffer_base;
	bi->fb.width = info->horizontal_resolution;
	bi->fb.height = info->vertical_resolution;
	bi->fb.stride = info->pixels_per_scan_line * 4u;
}

/* Room for the firmware's memory map (descriptors are about 48 bytes each). */
#define MEMORY_MAP_SIZE 16384u

static u8 memory_map[MEMORY_MAP_SIZE] __attribute__((aligned(16)));

static u32 region_type(u32 efi_type)
{
	switch (efi_type) {
	case EFI_CONVENTIONAL_MEMORY:
	case EFI_BOOT_SERVICES_CODE:
	case EFI_BOOT_SERVICES_DATA:
		return BOOT_MEM_USABLE; /* the firmware is gone once the kernel runs */
	case EFI_LOADER_CODE:
	case EFI_LOADER_DATA:
		return BOOT_MEM_LOADER;
	case EFI_ACPI_RECLAIM_MEMORY:
		return BOOT_MEM_ACPI_RECLAIM;
	case EFI_ACPI_MEMORY_NVS:
		return BOOT_MEM_ACPI_NVS;
	default:
		return BOOT_MEM_RESERVED;
	}
}

/* Turn the final memory map into boot_info regions, merging neighbours of one type. */
static void fill_regions(struct boot_info *bi, u64 map_size, u64 desc_size)
{
	bi->nregions = 0;
	for (u64 off = 0; off + desc_size <= map_size; off += desc_size) {
		const struct efi_memory_descriptor *d = (const void *)(memory_map + off);
		u32 type = region_type(d->type);
		u64 base = d->physical_start, len = d->number_of_pages * EFI_PAGE_SIZE;
		struct boot_mem_region *last = bi->nregions ? &bi->regions[bi->nregions - 1] : NULL;

		if (last && last->type == type && last->base + last->size == base) {
			last->size += len;
		} else if (bi->nregions < BOOT_INFO_MAX_REGIONS) {
			bi->regions[bi->nregions].base = base;
			bi->regions[bi->nregions].size = len;
			bi->regions[bi->nregions].type = type;
			bi->regions[bi->nregions].reserved = 0;
			bi->nregions++;
		}
	}
}

/* The kernel's entry point uses the System V calling convention (it is an ELF program). */
typedef void __attribute__((sysv_abi)) (*kernel_entry_fn)(struct boot_info *bi);

/* Handed to the kernel; it lies in the loader's own memory (BOOT_MEM_LOADER). */
static struct boot_info boot_info;

static bool guid_equal(const struct efi_guid *a, const struct efi_guid *b)
{
	const u8 *x = (const u8 *)a, *y = (const u8 *)b;

	for (usize i = 0; i < sizeof(*a); i++)
		if (x[i] != y[i])
			return false;
	return true;
}

/* The ACPI root pointer (RSDP) from the configuration table, ACPI 2.0 or newer first. */
static u64 find_acpi(const struct efi_system_table *st)
{
	static const struct efi_guid acpi20 = EFI_ACPI_20_TABLE_GUID;
	static const struct efi_guid acpi10 = EFI_ACPI_10_TABLE_GUID;
	u64 old = 0;

	for (u64 i = 0; i < st->number_of_table_entries; i++) {
		const struct efi_configuration_table *t = &st->configuration_table[i];

		if (guid_equal(&t->vendor_guid, &acpi20))
			return (u64)(uptr)t->vendor_table;
		if (guid_equal(&t->vendor_guid, &acpi10))
			old = (u64)(uptr)t->vendor_table;
	}
	return old;
}

efi_status efi_main(efi_handle image, struct efi_system_table *st)
{
	struct boot_info *bi = &boot_info;
	u8 *file;

	uart16550_init(COM1);
	puts_serial("\n" OS001_NAME " UEFI loader " OS001_VERSION "\n");
	puts_console(st, OS001_NAME " UEFI loader " OS001_VERSION "\n");
	puts_serial("UEFI:   ");
	put_dec(st->hdr.revision >> 16);
	serial_putc('.');
	put_dec((st->hdr.revision & 0xffffu) / 10);
	puts_serial(", firmware ");
	put_ucs2(st->firmware_vendor);
	puts_serial("\n");

	/* The firmware resets the machine after 5 minutes unless the watchdog is stopped
	 * (7.5, SetWatchdogTimer). */
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);

	u64 size = read_kernel(image, st, &file);
	u64 entry = load_elf(st, file, size, bi);

	puts_serial("Loader: kernel " KERNEL_PATH_ASCII ", ");
	put_dec(size);
	puts_serial(" bytes, at ");
	put_hex(bi->kernel_base);
	puts_serial(" - ");
	put_hex(bi->kernel_end);
	puts_serial(", entry ");
	put_hex(entry);
	puts_serial("\n");
	find_screen(st, bi);
	find_boot_partition(image, st, bi);
	bi->acpi_rsdp = find_acpi(st);
	puts_serial("Loader: ACPI root pointer at ");
	put_hex(bi->acpi_rsdp);
	puts_serial("\n");

	/*
	 * Leave the firmware (7.4, ExitBootServices). It needs the key of the current memory
	 * map; nothing may allocate between reading the map and exiting, and if the key is
	 * stale the map is read again once.
	 */
	u64 map_size, key, desc_size;
	u32 desc_version;
	efi_status s = EFI_INVALID_PARAMETER;

	for (int tries = 0; tries < 2 && s != EFI_SUCCESS; tries++) {
		map_size = sizeof(memory_map);
		if (st->boot_services->get_memory_map(
			&map_size, (struct efi_memory_descriptor *)memory_map, &key, &desc_size,
			&desc_version) != EFI_SUCCESS)
			fail(st, "cannot read the memory map");
		s = st->boot_services->exit_boot_services(image, key);
	}
	if (s != EFI_SUCCESS)
		fail(st, "the firmware would not hand over the machine");

	/* From here on no firmware service may be called; COM1 is ours alone. */
	fill_regions(bi, map_size, desc_size);
	bi->magic = BOOT_INFO_MAGIC;
	puts_serial("Loader: left UEFI, starting the kernel\n");
	__asm__ volatile("cli");
	((kernel_entry_fn)entry)(bi);
	for (;;)
		__asm__ volatile("cli; hlt");
}
