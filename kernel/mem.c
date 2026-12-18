/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Physical memory discovery: RAM ranges from the Device Tree the loader passes,
 * then the page allocator over that RAM minus everything already in use. Started by
 * Wyrm OS's UEFI loader, only the RAM the UEFI memory map calls usable is handed out.
 */

#include "boot_info.h"
#include "lib/fdt.h"
#include "lib/kprintf.h"
#include "mem.h"
#include "pmm.h"

#define MIB (1024ul * 1024ul)

/*
 * Ranges kept from the allocator: image, low memory, the DTB and its /memreserve/
 * entries, and the gaps between joined UEFI ranges.
 */
#define MEM_MAX_RSVMAP	 8
#define MEM_MAX_RESERVED (3 + MEM_MAX_RSVMAP + (int)BOOT_INFO_MAX_REGIONS)

/* Image bounds from the linker script (arch/aarch64/kernel.ld); include the boot stack. */
extern char kernel_start[];
extern char kernel_end[];

static struct fdt_mem_region regions[MEM_MAX_REGIONS];
static const struct boot_info *boot_info_valid;
static int region_count;
static u64 total_bytes;

static void add_reserved(struct pmm_range *list, int *n, u64 base, u64 size)
{
	if (size && *n < MEM_MAX_RESERVED) {
		list[*n].base = base;
		list[*n].size = size;
		(*n)++;
	}
}

/* True if [base, base + size) lies inside one RAM range from the Device Tree. */
static bool in_ram(u64 base, u64 size)
{
	for (int i = 0; i < region_count; i++)
		if (base >= regions[i].base && size <= regions[i].size &&
		    base - regions[i].base <= regions[i].size - size)
			return true;
	return false;
}

/*
 * The loader's struct boot_info at addr, if it is one: inside RAM, aligned, with our
 * magic and a region count in bounds. Anything else is ignored (the arm64 boot protocol
 * passes 0 there).
 */
static const struct boot_info *uefi_boot_info(uptr addr)
{
	const struct boot_info *bi = (const struct boot_info *)addr;

	if (!addr)
		return NULL;
	if ((addr & 7) || !in_ram(addr, sizeof(*bi)) || bi->magic != BOOT_INFO_MAGIC ||
	    bi->nregions > BOOT_INFO_MAX_REGIONS) {
		kprintf("UEFI:   ignoring a boot_info at %p that is not valid\n", (void *)addr);
		return NULL;
	}
	return bi;
}

/*
 * The usable regions of the UEFI memory map, each cut to the Device Tree's RAM (a
 * region outside RAM is never handed out), sorted by address. Returns their number, or
 * -1 if there are too many or two of them overlap (a broken map, not used).
 */
static int uefi_usable(const struct boot_info *bi, struct pmm_range *out)
{
	int n = 0;

	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		if (r->type != BOOT_MEM_USABLE || !r->size || r->base + r->size < r->base)
			continue;
		for (int k = 0; k < region_count; k++) {
			u64 lo = r->base > regions[k].base ? r->base : regions[k].base;
			u64 end = regions[k].base + regions[k].size;
			u64 hi = r->base + r->size < end ? r->base + r->size : end;

			if (lo >= hi)
				continue;
			if (n == (int)BOOT_INFO_MAX_REGIONS)
				return -1;
			/* Insertion sort: the map is not sorted by the specification. */
			int j = n++;

			for (; j > 0 && out[j - 1].base > lo; j--)
				out[j] = out[j - 1];
			out[j].base = lo;
			out[j].size = hi - lo;
		}
	}
	for (int i = 0; i + 1 < n; i++)
		if (out[i].base + out[i].size > out[i + 1].base)
			return -1;
	return n;
}

/*
 * Bytes of the UEFI map between the lowest and the highest RAM address that are neither
 * usable nor the loader's: the firmware's runtime code and data, reserved memory and its
 * ACPI tables. (Without a device tree these lie between the RAM regions, not in them.)
 */
static u64 uefi_firmware_bytes(const struct boot_info *bi)
{
	u64 lo = regions[0].base,
	    hi = regions[region_count - 1].base + regions[region_count - 1].size;
	u64 sum = 0;

	for (int i = 0; i < region_count; i++) {
		if (regions[i].base < lo)
			lo = regions[i].base;
		if (regions[i].base + regions[i].size > hi)
			hi = regions[i].base + regions[i].size;
	}
	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		if (r->type != BOOT_MEM_USABLE && r->type != BOOT_MEM_LOADER &&
		    r->base + r->size > r->base && r->base >= lo && r->base + r->size <= hi)
			sum += r->size;
	}
	return sum;
}

/*
 * Start the allocator on the usable UEFI regions. At most PMM_MAX_REGIONS become
 * allocator ranges: beyond that, the neighbours with the smallest gap are joined and the
 * gap is reserved instead. Returns the number of ranges, or 0 if the map is not usable.
 */
static int uefi_pages_init(const struct boot_info *bi, uptr dtb, struct pmm_range *reserved,
			   int *nres)
{
	static struct pmm_range all[BOOT_INFO_MAX_REGIONS];
	int n = uefi_usable(bi, all);

	if (n <= 0) {
		kprintf("UEFI:   memory map not usable (%s)\n",
			n ? "too many or overlapping regions" : "no usable RAM");
		return 0;
	}
	kprintf("UEFI:   memory map from the loader, %u regions; %lu KiB kept for the "
		"firmware\n",
		(unsigned)bi->nregions, (unsigned long)(uefi_firmware_bytes(bi) / 1024));
	while (n > PMM_MAX_REGIONS) {
		int best = 0;
		u64 best_gap = ~0ull;

		for (int i = 0; i + 1 < n; i++) {
			u64 gap = all[i + 1].base - (all[i].base + all[i].size);

			if (gap < best_gap) {
				best_gap = gap;
				best = i;
			}
		}
		add_reserved(reserved, nres, all[best].base + all[best].size, best_gap);
		all[best].size = all[best + 1].base + all[best + 1].size - all[best].base;
		for (int i = best + 1; i + 1 < n; i++)
			all[i] = all[i + 1];
		n--;
	}
	/* The kernel, the device tree and the screen may lie in memory UEFI calls usable. */
	if (bi->fb.format != BOOT_FB_NONE &&
	    in_ram(bi->fb.base, (u64)bi->fb.stride * bi->fb.height))
		add_reserved(reserved, nres, bi->fb.base, (u64)bi->fb.stride * bi->fb.height);
	add_reserved(reserved, nres, (u64)(uptr)kernel_start,
		     (u64)(uptr)kernel_end - (u64)(uptr)kernel_start);
	if (dtb)
		add_reserved(reserved, nres, dtb, fdt_total_size((const void *)dtb));
	if (!pmm_init(all, n, reserved, *nres)) {
		kprintf("Pages:  allocator not started (no room for its bitmap)\n");
		return n;
	}
	kprintf("Pages:  %lu free of %lu (%lu KB each), from the UEFI memory map in %d "
		"range%s\n",
		(unsigned long)pmm_free_count(), (unsigned long)pmm_total_count(),
		(unsigned long)(PMM_PAGE_SIZE / 1024), n, n == 1 ? "" : "s");
	return n;
}

static void pages_init(uptr dtb, uptr boot_info)
{
	struct pmm_range ram[MEM_MAX_REGIONS];
	static struct pmm_range reserved[MEM_MAX_RESERVED];
	struct fdt_mem_region rsv[MEM_MAX_RSVMAP];
	int nres = 0;
	u64 kstart = (u64)(uptr)kernel_start;
	const struct boot_info *bi = uefi_boot_info(boot_info);

	boot_info_valid = bi;
	if (bi && uefi_pages_init(bi, dtb, reserved, &nres))
		return;
	nres = 0;
	for (int i = 0; i < region_count; i++) {
		ram[i].base = regions[i].base;
		ram[i].size = regions[i].size;
		/*
		 * RAM below the image in the same range belongs to the loader: on the Pi the
		 * firmware's stub and the secondary-core spin table (release addresses
		 * 0xd8-0xf0) live at the bottom of RAM, and QEMU places the same there.
		 */
		if (kstart >= regions[i].base && kstart < regions[i].base + regions[i].size)
			add_reserved(reserved, &nres, regions[i].base, kstart - regions[i].base);
	}
	add_reserved(reserved, &nres, kstart, (u64)(uptr)kernel_end - kstart);
	if (!dtb) {
		kprintf("Pages:  allocator not started (the UEFI memory map is not usable)\n");
		return;
	}
	add_reserved(reserved, &nres, dtb, fdt_total_size((const void *)dtb));

	int nrsv = fdt_reserved_regions((const void *)dtb, rsv, MEM_MAX_RSVMAP);

	for (int i = 0; i < nrsv && i < MEM_MAX_RSVMAP; i++)
		add_reserved(reserved, &nres, rsv[i].base, rsv[i].size);
	if (nrsv > MEM_MAX_RSVMAP)
		kprintf("Pages:  warning: only %d of %d /memreserve/ entries kept\n",
			MEM_MAX_RSVMAP, nrsv);

	if (!pmm_init(ram, region_count, reserved, nres)) {
		kprintf("Pages:  allocator not started (no room for its bitmap)\n");
		return;
	}
	kprintf("Pages:  %lu free of %lu (%lu KB each)\n", (unsigned long)pmm_free_count(),
		(unsigned long)pmm_total_count(), (unsigned long)(PMM_PAGE_SIZE / 1024));
}

/*
 * Without a device tree (ACPI firmware), RAM is what the UEFI memory map says is RAM:
 * usable, the loader's and the ACPI tables', sorted and merged. Beyond MEM_MAX_REGIONS,
 * neighbours with the smallest gap are joined (the gap is then mapped like RAM but never
 * handed out: the allocator only takes usable regions). Returns the number of regions,
 * or 0 if there is no struct boot_info at addr.
 */
static int uefi_ram(uptr addr)
{
	const struct boot_info *bi = (const struct boot_info *)addr;
	struct fdt_mem_region all[BOOT_INFO_MAX_REGIONS];
	int n = 0;

	/* Nothing else says where RAM is, so it cannot be checked to lie in RAM first. */
	if (!addr || (addr & 7) || bi->magic != BOOT_INFO_MAGIC ||
	    bi->nregions > BOOT_INFO_MAX_REGIONS)
		return 0;
	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		if ((r->type != BOOT_MEM_USABLE && r->type != BOOT_MEM_LOADER &&
		     r->type != BOOT_MEM_ACPI_RECLAIM && r->type != BOOT_MEM_ACPI_NVS) ||
		    !r->size || r->base + r->size < r->base)
			continue;

		int j = n++;

		for (; j > 0 && all[j - 1].base > r->base; j--)
			all[j] = all[j - 1];
		all[j].base = r->base;
		all[j].size = r->size;
	}
	/* Merge neighbours and overlaps. */
	int m = 0;

	for (int i = 0; i < n; i++) {
		if (m && all[i].base <= all[m - 1].base + all[m - 1].size) {
			u64 end = all[i].base + all[i].size;

			if (end > all[m - 1].base + all[m - 1].size)
				all[m - 1].size = end - all[m - 1].base;
		} else {
			all[m++] = all[i];
		}
	}
	while (m > MEM_MAX_REGIONS) {
		int best = 0;
		u64 best_gap = ~0ull;

		for (int i = 0; i + 1 < m; i++) {
			u64 gap = all[i + 1].base - (all[i].base + all[i].size);

			if (gap < best_gap) {
				best_gap = gap;
				best = i;
			}
		}
		all[best].size = all[best + 1].base + all[best + 1].size - all[best].base;
		for (int i = best + 1; i + 1 < m; i++)
			all[i] = all[i + 1];
		m--;
	}
	for (int i = 0; i < m; i++)
		regions[i] = all[i];
	return m;
}

void mem_init(uptr dtb, uptr boot_info)
{
	int n;
	const char *from = "";

	if (dtb && fdt_valid((const void *)dtb)) {
		n = fdt_memory_regions((const void *)dtb, regions, MEM_MAX_REGIONS);
		if (n <= 0) {
			kprintf("RAM:    unknown (no memory node in the Device Tree)\n");
			return;
		}
	} else {
		dtb = 0;
		n = uefi_ram(boot_info);
		if (n <= 0) {
			kprintf("RAM:    unknown (no valid Device Tree or UEFI memory map from the "
				"loader)\n");
			return;
		}
		from = ", from the UEFI memory map";
	}
	region_count = n;
	for (int i = 0; i < n; i++)
		total_bytes += regions[i].size;

	kprintf("RAM:    %lu MiB in %d region%s%s\n", (unsigned long)(total_bytes / MIB), n,
		n == 1 ? "" : "s", from);
	for (int i = 0; i < n; i++)
		kprintf("        %p - %p (%lu MiB)\n", (void *)regions[i].base,
			(void *)(regions[i].base + regions[i].size - 1),
			(unsigned long)(regions[i].size / MIB));

	pages_init(dtb, boot_info);
}

int mem_region_count(void)
{
	return region_count;
}

const struct fdt_mem_region *mem_region(int i)
{
	return (i >= 0 && i < region_count) ? &regions[i] : NULL;
}

const struct boot_info *mem_boot_info(void)
{
	return boot_info_valid;
}

bool mem_in_ram(u64 base, u64 size)
{
	return in_ram(base, size);
}

u64 mem_total(void)
{
	return total_bytes;
}
