/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Physical memory on x86_64 PCs: the UEFI memory map handed over by the loader becomes
 * the page allocator's RAM (kernel/pmm.c), minus what must not be handed out yet.
 */

#include "arch/x86_64/mem.h"
#include "lib/kprintf.h"
#include "pmm.h"

/* Kept from the allocator: the first MiB (legacy BIOS areas, and later the start-up
 * code for the other CPU cores, which must sit below 1 MiB: Intel SDM Vol. 3A, 9.4.4). */
#define LOW_MEMORY_END 0x100000ull

#define MEM_MAX_RESERVED 256

/*
 * 4- and 5-level paging entries (Intel SDM Vol. 3A, section 4.5, Tables 4-15 to 4-20):
 * bit 0 present, bit 1 writable, bit 7 a large page at the PDPT (level 3) and PD
 * (level 2) levels; bits 51:12 the address of the next table or 4 KiB page, 51:21 of a
 * 2 MiB page, 51:30 of a 1 GiB page.
 */
#define PTE_PRESENT   (1ull << 0)
#define PTE_WRITABLE  (1ull << 1)
#define PTE_LARGE     (1ull << 7)
#define PTE_ADDR_MASK 0x000ffffffffff000ull
#define PT_ENTRIES    512
#define PT_INDEX_BITS 9
#define CR4_LA57      (1ull << 12)

struct reserved_list {
	struct pmm_range r[MEM_MAX_RESERVED];
	int n;
	bool overflow;
};

/* What the walk of the firmware's page tables kept. */
struct walk_counts {
	u32 tables;
	u64 readonly_pages;
};

/* Adds [base, base + size); a range that directly follows the last one extends it. */
static void reserve(struct reserved_list *l, u64 base, u64 size)
{
	if (!size)
		return;
	if (l->n && l->r[l->n - 1].base + l->r[l->n - 1].size == base) {
		l->r[l->n - 1].size += size;
		return;
	}
	if (l->n == MEM_MAX_RESERVED) {
		l->overflow = true;
		return;
	}
	l->r[l->n].base = base;
	l->r[l->n].size = size;
	l->n++;
}

/*
 * Until the kernel has its own page tables it runs on the firmware's identity mapping,
 * and UEFI reports the pages of those tables as ordinary boot-services memory. Walk them
 * from CR3 and keep from the allocator every table page and every page this mapping
 * does not let the kernel write (the firmware maps its own code read-only), since a
 * page handed out must be writable. A page is writable only if every level allows it
 * (Intel SDM Vol. 3A, 4.6.1).
 */
static void walk_tables(struct reserved_list *l, struct walk_counts *c, u64 table, int level,
			bool writable_above)
{
	const u64 *e = (const u64 *)(uptr)table;

	reserve(l, table, PMM_PAGE_SIZE);
	c->tables++;
	for (int i = 0; i < PT_ENTRIES; i++) {
		if (!(e[i] & PTE_PRESENT))
			continue;
		bool writable = writable_above && (e[i] & PTE_WRITABLE);
		bool leaf = level == 1 || ((level == 2 || level == 3) && (e[i] & PTE_LARGE));

		if (!leaf) {
			walk_tables(l, c, e[i] & PTE_ADDR_MASK, level - 1, writable);
			continue;
		}
		if (writable)
			continue;
		u64 size = PMM_PAGE_SIZE << ((level - 1) * PT_INDEX_BITS);

		reserve(l, e[i] & PTE_ADDR_MASK & ~(size - 1), size);
		c->readonly_pages += size / PMM_PAGE_SIZE;
	}
}

static u64 read_cr3(void)
{
	u64 v;

	__asm__ volatile("movq %%cr3, %0" : "=r"(v));
	return v;
}

static u64 read_cr4(void)
{
	u64 v;

	__asm__ volatile("movq %%cr4, %0" : "=r"(v));
	return v;
}

/*
 * Usable regions arrive sorted and merged (boot/uefi/loader.c). Up to PMM_MAX_REGIONS
 * become allocator ranges; beyond that, neighbours separated by the smallest gap are
 * joined and the gap is reserved instead (its bitmap bits are cheap).
 */
/* Kept by the walk of the firmware's page tables, and the usable RAM before joining. */
static struct reserved_list firmware_kept;
static struct pmm_range usable[BOOT_INFO_MAX_REGIONS];
static int usable_count;
static bool pages_ready;

static int build_ram(const struct boot_info *bi, struct pmm_range *ram, struct reserved_list *res)
{
	struct pmm_range all[BOOT_INFO_MAX_REGIONS];
	int n = 0;

	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		if (r->type != BOOT_MEM_USABLE || r->base + r->size <= LOW_MEMORY_END)
			continue;
		all[n].base = r->base < LOW_MEMORY_END ? LOW_MEMORY_END : r->base;
		all[n].size = r->base + r->size - all[n].base;
		usable[n] = all[n];
		n++;
	}
	usable_count = n;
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
		reserve(res, all[best].base + all[best].size, best_gap);
		all[best].size = all[best + 1].base + all[best + 1].size - all[best].base;
		for (int i = best + 1; i + 1 < n; i++)
			all[i] = all[i + 1];
		n--;
	}
	for (int i = 0; i < n; i++)
		ram[i] = all[i];
	return n;
}

void x86_mem_init(const struct boot_info *bi)
{
	static struct reserved_list gaps;
	static struct pmm_range all_reserved[2 * MEM_MAX_RESERVED];
	struct pmm_range ram[PMM_MAX_REGIONS];
	int nram = build_ram(bi, ram, &gaps);
	struct walk_counts walk = {0, 0};
	int nres = 0;

	walk_tables(&firmware_kept, &walk, read_cr3() & PTE_ADDR_MASK,
		    read_cr4() & CR4_LA57 ? 5 : 4, true);
	if (gaps.overflow || firmware_kept.overflow) {
		kprintf("Pages:  allocator not started (more than %d reserved ranges)\n",
			MEM_MAX_RESERVED);
		return;
	}
	for (int i = 0; i < gaps.n; i++)
		all_reserved[nres++] = gaps.r[i];
	for (int i = 0; i < firmware_kept.n; i++)
		all_reserved[nres++] = firmware_kept.r[i];
	if (!pmm_init(ram, nram, all_reserved, nres)) {
		kprintf(
		    "Pages:  allocator not started (no usable RAM or no room for its bitmap)\n");
		return;
	}
	pages_ready = true;
	kprintf("Pages:  %lu free of %lu (%lu KB each) in %d ranges\n",
		(unsigned long)pmm_free_count(), (unsigned long)pmm_total_count(),
		(unsigned long)(PMM_PAGE_SIZE / 1024), nram);
	kprintf("        kept for now: %u firmware page tables, %lu read-only mapped pages\n",
		walk.tables, (unsigned long)walk.readonly_pages);
}

bool x86_mem_ready(void)
{
	return pages_ready;
}

/*
 * Once the kernel runs on its own page tables, the firmware's tables and the pages they
 * mapped read-only (firmware code, no longer used after ExitBootServices) are ordinary
 * free RAM. Only pages inside the usable regions are given back: the same walk also
 * covered memory the firmware or the loader still owns.
 */
usize x86_mem_release_firmware(void)
{
	usize released = 0;

	for (int i = 0; i < firmware_kept.n; i++) {
		u64 end = firmware_kept.r[i].base + firmware_kept.r[i].size;

		for (u64 p = firmware_kept.r[i].base; p < end; p += PMM_PAGE_SIZE) {
			for (int k = 0; k < usable_count; k++) {
				if (p >= usable[k].base &&
				    p + PMM_PAGE_SIZE <= usable[k].base + usable[k].size) {
					released += pmm_free_page(p);
					break;
				}
			}
		}
	}
	firmware_kept.n = 0;
	return released;
}
