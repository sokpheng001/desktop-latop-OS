/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * The part of the UEFI loaders every architecture shares (boot/uefi/kload.h), written
 * from the UEFI 2.10 specification (Simple File System and File protocols, 13.4-13.5;
 * AllocatePages, 7.2) and the ELF-64 Object File Format 1.5.
 */

#include "kload.h"
#include "devpath.h"
#include "screenmode.h"
#include "kernel_sig.h"

/* The kernel file is read whole into a buffer of this many pages (4 MiB). */
#define KERNEL_FILE_PAGES 1024u
/* The signature file: exactly one SLH-DSA-SHAKE-256s signature (29792 bytes, 8 pages). */
#define SIG_FILE_PAGES	  ((SLHDSA_SIG_BYTES + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE)

/* ELF64 file header and program header: the fields the loader needs. */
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

#define ELF_CLASS_64  2u
#define ELF_DATA_LSB  1u
#define ELF_TYPE_EXEC 2u
#define ELF_PT_LOAD   1u

void loader_put_dec(u64 v)
{
	char buf[21];
	int n = 20;

	buf[n] = '\0';
	do
		buf[--n] = (char)('0' + v % 10);
	while ((v /= 10) != 0);
	loader_puts(buf + n);
}

void loader_put_hex(u64 v)
{
	char buf[19] = "0x";

	for (int i = 0; i < 16; i++)
		buf[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 0xfu];
	buf[18] = '\0';
	loader_puts(buf);
}

void loader_fail(struct efi_system_table *st, const char *why)
{
	loader_puts("Loader: ");
	loader_puts(why);
	loader_puts(", halting\n");
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);
	loader_halt(st, why);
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
		loader_fail(st, "cannot open the boot disk");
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
		loader_fail(st, why);
	if (st->boot_services->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages,
					      &buf) != EFI_SUCCESS)
		loader_fail(st, "out of memory for the boot files");
	if (file->read(file, &size, (void *)buf) != EFI_SUCCESS || size == 0 ||
	    size == pages * EFI_PAGE_SIZE)
		loader_fail(st, why);
	file->close(file);
	*out = (u8 *)buf;
	return size;
}

/*
 * The kernel and its signature. The signature is checked over the whole file before any
 * of the file is parsed, so an ELF header made by an attacker never reaches kload_elf
 * (FIPS 205, Algorithm 24: pure SLH-DSA with the context KERNEL_SIG_CONTEXT).
 */
u64 kload_read_kernel(efi_handle image, struct efi_system_table *st, u8 **out)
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
		loader_fail(st, "the kernel's signature is not valid (refusing a changed kernel)");

	/* The start of PK.root names the key, so a boot report shows which key it trusted. */
	char key[17];

	for (u32 i = 0; i < 8; i++) {
		key[2 * i] = "0123456789abcdef"[kernel_sig_pubkey[SLHDSA_N + i] >> 4];
		key[2 * i + 1] = "0123456789abcdef"[kernel_sig_pubkey[SLHDSA_N + i] & 0xf];
	}
	key[16] = '\0';
	loader_puts("Loader: kernel signature OK (SLH-DSA-SHAKE-256s, key ");
	loader_puts(key);
	loader_puts("...)\n");
	return size;
}

u64 kload_elf(struct efi_system_table *st, const u8 *file, u64 size, u16 machine, u64 *lo_out,
	      u64 *hi_out)
{
	const struct elf64_header *eh = (const void *)file;
	u64 lo = ~0ull, hi = 0;

	if (size < sizeof(*eh) || eh->ident[0] != 0x7f || eh->ident[1] != 'E' ||
	    eh->ident[2] != 'L' || eh->ident[3] != 'F' || eh->ident[4] != ELF_CLASS_64 ||
	    eh->ident[5] != ELF_DATA_LSB || eh->type != ELF_TYPE_EXEC || eh->machine != machine ||
	    eh->phentsize != sizeof(struct elf64_phdr) || eh->phoff > size ||
	    (u64)eh->phnum * sizeof(struct elf64_phdr) > size - eh->phoff)
		loader_fail(st, "the kernel is not an ELF executable for this CPU");

	const struct elf64_phdr *ph = (const void *)(file + eh->phoff);

	/* First pass: check every segment and find the range they cover. */
	for (u16 i = 0; i < eh->phnum; i++) {
		if (ph[i].type != ELF_PT_LOAD || ph[i].memsz == 0)
			continue;
		if (ph[i].filesz > ph[i].memsz || ph[i].offset > size ||
		    ph[i].filesz > size - ph[i].offset ||
		    ph[i].paddr + ph[i].memsz + EFI_PAGE_SIZE < ph[i].paddr)
			loader_fail(st, "a kernel segment lies outside the file or memory");

		u64 start = ph[i].paddr & ~(EFI_PAGE_SIZE - 1);
		u64 end = (ph[i].paddr + ph[i].memsz + EFI_PAGE_SIZE - 1) & ~(EFI_PAGE_SIZE - 1);

		lo = start < lo ? start : lo;
		hi = end > hi ? end : hi;
	}
	if (hi == 0 || eh->entry < lo || eh->entry >= hi)
		loader_fail(st, "the kernel has no code at its entry point");

	u64 at = lo;

	if (st->boot_services->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
					      (hi - lo) / EFI_PAGE_SIZE, &at) != EFI_SUCCESS)
		loader_fail(st, "the kernel's memory is not free");

	/* Second pass: copy each segment, then the zeros after its file part (.bss). */
	for (u16 i = 0; i < eh->phnum; i++) {
		if (ph[i].type != ELF_PT_LOAD || ph[i].memsz == 0)
			continue;
		copy((void *)(uptr)ph[i].paddr, file + ph[i].offset, ph[i].filesz);
		zero((void *)(uptr)(ph[i].paddr + ph[i].filesz), ph[i].memsz - ph[i].filesz);
	}

	loader_puts("Loader: kernel " KERNEL_PATH_ASCII ", ");
	loader_put_dec(size);
	loader_puts(" bytes, at ");
	loader_put_hex(lo);
	loader_puts(" - ");
	loader_put_hex(hi);
	loader_puts(", entry ");
	loader_put_hex(eh->entry);
	loader_puts("\n");
	*lo_out = lo;
	*hi_out = hi;
	return eh->entry;
}

/* Memory types simplified for the kernel (UEFI 2.10, 7.2, Table 7.10). */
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

void kload_regions(struct boot_info *bi, const u8 *map, u64 map_size, u64 desc_size)
{
	bi->nregions = 0;
	for (u64 off = 0; off + desc_size <= map_size; off += desc_size) {
		const struct efi_memory_descriptor *d = (const void *)(map + off);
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

/* Modes looked at when choosing one; firmware rarely offers more. */
#define KLOAD_MAX_MODES 64u

/*
 * Switch to the mode of the display's own size (its EDID's preferred timing), if the
 * firmware offers it; otherwise keep the firmware's mode. A failed switch keeps it too.
 */
static void choose_mode(struct efi_system_table *st, struct efi_graphics_output *gop)
{
	static const struct efi_guid edid_guid = EFI_EDID_ACTIVE_PROTOCOL_GUID;
	static struct screenmode modes[KLOAD_MAX_MODES];
	struct efi_boot_services *bs = st->boot_services;
	struct efi_edid_active *edid;
	u32 w, h, n = gop->mode->max_mode;

	if (bs->locate_protocol(&edid_guid, NULL, (void **)&edid) != EFI_SUCCESS ||
	    !screenmode_edid_size(edid->edid, edid->size_of_edid, &w, &h))
		return;
	if (n > KLOAD_MAX_MODES)
		n = KLOAD_MAX_MODES;
	for (u32 i = 0; i < n; i++) {
		struct efi_gop_mode_info *info;
		u64 size;

		modes[i].usable = false;
		if (gop->query_mode(gop, i, &size, &info) != EFI_SUCCESS)
			continue;
		if (size >= sizeof(*info)) {
			modes[i].width = info->horizontal_resolution;
			modes[i].height = info->vertical_resolution;
			modes[i].usable = info->pixel_format == EFI_PIXEL_BGR_RESERVED_8BIT ||
					  info->pixel_format == EFI_PIXEL_RGB_RESERVED_8BIT;
		}
		bs->free_pool(info);
	}

	u32 pick = screenmode_pick(modes, n, gop->mode->mode, w, h);

	if (pick == SCREENMODE_KEEP || gop->set_mode(gop, pick) != EFI_SUCCESS)
		return;
	loader_puts("Loader: screen set to ");
	loader_put_dec(w);
	loader_puts("x");
	loader_put_dec(h);
	loader_puts(", the display's own size\n");
}

/* Graphics Output Protocol (UEFI 2.10, 12.9). */
void kload_find_screen(struct efi_system_table *st, struct boot_info *bi)
{
	static const struct efi_guid gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
	struct efi_graphics_output *gop;

	bi->fb.format = BOOT_FB_NONE;
	if (st->boot_services->locate_protocol(&gop_guid, NULL, (void **)&gop) != EFI_SUCCESS ||
	    !gop->mode || !gop->mode->info)
		return;
	choose_mode(st, gop);
	if (!gop->mode->info)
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

/*
 * The GPT partition the loader was read from, from its device's path (UEFI 2.10, 10.3.5.1),
 * so the kernel can use the same volume. Not known when booted from a disk without a GPT.
 */
void kload_find_boot_partition(efi_handle image, struct efi_system_table *st, struct boot_info *bi)
{
	static const struct efi_guid loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	static const struct efi_guid path_guid = EFI_DEVICE_PATH_PROTOCOL_GUID;
	struct efi_boot_services *bs = st->boot_services;
	struct efi_loaded_image *li;
	const u8 *path;
	char hex[2 * GPT_GUID_BYTES + 1];

	if (bs->handle_protocol(image, &loaded_image_guid, (void **)&li) != EFI_SUCCESS ||
	    bs->handle_protocol(li->device_handle, &path_guid, (void **)&path) != EFI_SUCCESS ||
	    !devpath_gpt_partition(path, DEVPATH_MAX_BYTES, bi->boot_part_guid)) {
		loader_puts("Loader: not booted from a GPT partition\n");
		return;
	}
	bi->boot_part_known = 1;
	for (u32 i = 0; i < GPT_GUID_BYTES; i++) {
		hex[2 * i] = "0123456789abcdef"[bi->boot_part_guid[i] >> 4];
		hex[2 * i + 1] = "0123456789abcdef"[bi->boot_part_guid[i] & 0xf];
	}
	hex[2 * GPT_GUID_BYTES] = '\0';
	loader_puts("Loader: booted from GPT partition ");
	loader_puts(hex);
	loader_puts("\n");
}
