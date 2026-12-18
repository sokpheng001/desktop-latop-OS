/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * The kernel's own page tables on x86_64, replacing the firmware's identity mapping
 * (Intel SDM Vol. 3A, chapter 4). Physical memory stays identity-mapped, but only what
 * the kernel needs, each with the least privilege that works:
 *   kernel code        read-only, executable
 *   kernel constants   read-only, not executable
 *   kernel data, stack writable, not executable; the page below the boot stack unmapped
 *   RAM, loader data   writable, not executable
 *   ACPI tables        read-only, not executable
 *   framebuffer        writable, not executable
 *   page 0             unmapped, so a NULL pointer faults
 * Everything else (firmware runtime areas, device memory) stays unmapped. The CPU's own
 * protections are turned on where it has them: no-execute (EFER.NXE), write protection
 * in the kernel (CR0.WP), and SMEP, SMAP and UMIP (CR4), which stop the kernel from
 * running or touching user memory by mistake and user programs from reading the
 * descriptor table addresses.
 */

#include "arch/x86_64/mem.h"
#include "lib/kprintf.h"
#include "lib/string.h"
#include "arch.h"
#include "pmm.h"
#include "user.h"

/* Paging entry bits (Intel SDM Vol. 3A, Tables 4-14 to 4-20). */
#define PTE_PRESENT   (1ull << 0)
#define PTE_WRITABLE  (1ull << 1)
#define PTE_PWT	      (1ull << 3)
#define PTE_PCD	      (1ull << 4)
#define PTE_USER      (1ull << 2)
#define PTE_LARGE     (1ull << 7)
#define PTE_NX	      (1ull << 63)
#define PTE_ADDR_MASK 0x000ffffffffff000ull

#define PT_ENTRIES    512
#define PT_INDEX_BITS 9
#define PAGE_4K	      0x1000ull
#define PAGE_2M	      0x200000ull

/* Control registers and MSRs (Intel SDM Vol. 3A, 2.5 and 2.2.1; Vol. 4 for the MSR). */
#define CR0_WP	 (1ull << 16)
#define CR4_UMIP (1ull << 11)
#define CR4_LA57 (1ull << 12)
#define CR4_SMEP (1ull << 20)
#define CR4_SMAP (1ull << 21)
#define MSR_EFER 0xc0000080u
#define EFER_NXE (1ull << 11)

/* CPUID feature bits (Intel SDM Vol. 2A, CPUID, Tables 3-8 and 3-8 continued). */
#define CPUID_EXT_FEATURES    0x80000001u
#define CPUID_EXT_EDX_NX      (1u << 20)
#define CPUID_STRUCT_FEATURES 7u
#define CPUID_7_EBX_SMEP      (1u << 7)
#define CPUID_7_EBX_SMAP      (1u << 20)
#define CPUID_7_ECX_UMIP      (1u << 2)

/* Permissions of a mapping, before the NX bit is dropped on CPUs without it. */
#define MAP_RX	   0ull
#define MAP_R	   PTE_NX
#define MAP_RW	   (PTE_WRITABLE | PTE_NX)
/* Device registers: uncached (PCD and PWT with the default PAT: UC; Intel SDM Vol. 3A, 13.12.3). */
#define MAP_DEVICE (PTE_WRITABLE | PTE_NX | PTE_PCD | PTE_PWT)

extern char kernel_start[], kernel_rodata_start[], kernel_data_start[], kernel_end[];
extern char boot_stack_guard[], boot_stack_bottom[];

static u64 *root;
static int levels;
static bool smap_on;
/* User address spaces alive: while there are any, the kernel's mappings are frozen,
 * since each space holds copies of the tables on the path to its user region. */
static u32 spaces;
static u64 nx_bit;
static bool out_of_pages;
static bool overlap;

static void cpuid(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d)
{
	__asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

static u64 rdmsr(u32 msr)
{
	u32 lo, hi;

	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((u64)hi << 32) | lo;
}

static void wrmsr(u32 msr, u64 v)
{
	__asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

static u64 *new_table(void)
{
	uptr p = pmm_alloc_page();

	if (!p) {
		out_of_pages = true;
		return NULL;
	}
	memset((void *)p, 0, PMM_PAGE_SIZE);
	return (u64 *)p;
}

static unsigned int pt_index(u64 va, int level)
{
	return (unsigned int)(va >> (12 + (level - 1) * PT_INDEX_BITS)) & (PT_ENTRIES - 1);
}

/*
 * Maps one page of 4 KiB (level 1) or 2 MiB (level 2). Tables above it get the most
 * permissive bits (writable, executable); the leaf entry alone decides, since the CPU
 * combines all levels (Intel SDM Vol. 3A, 4.6).
 */
static void map_page(u64 va, u64 pa, int leaf_level, u64 perm)
{
	u64 *t = root;

	for (int level = levels; level > leaf_level; level--) {
		u64 *e = &t[pt_index(va, level)];

		if (!(*e & PTE_PRESENT)) {
			u64 *next = new_table();

			if (!next)
				return;
			*e = (u64)(uptr)next | PTE_PRESENT | PTE_WRITABLE;
		}
		if (*e & PTE_LARGE) {
			overlap = true; /* would treat a 2 MiB page as a table */
			return;
		}
		t = (u64 *)(uptr)(*e & PTE_ADDR_MASK);
	}
	if (leaf_level == 2 && (t[pt_index(va, 2)] & PTE_PRESENT)) {
		overlap = true; /* would drop a table of 4 KiB pages */
		return;
	}
	t[pt_index(va, leaf_level)] = pa | PTE_PRESENT | (leaf_level == 2 ? PTE_LARGE : 0) |
				      (perm & ~PTE_NX) | (perm & nx_bit);
}

/* Identity-maps [base, end), page-aligned, with 2 MiB pages where they fit. */
static void map_range(u64 base, u64 end, u64 perm)
{
	base &= ~(PAGE_4K - 1);
	end = (end + PAGE_4K - 1) & ~(PAGE_4K - 1);
	for (u64 a = base; a < end && !out_of_pages;) {
		if (!(a & (PAGE_2M - 1)) && end - a >= PAGE_2M) {
			map_page(a, a, 2, perm);
			a += PAGE_2M;
		} else {
			map_page(a, a, 1, perm);
			a += PAGE_4K;
		}
	}
}

/* map_range without page 0 and the kernel image, which get their own mappings. */
static void map_ram(u64 base, u64 end, u64 perm)
{
	u64 kbase = (u64)(uptr)kernel_start, kend = (u64)(uptr)kernel_end;

	if (base < PAGE_4K)
		base = PAGE_4K;
	if (end <= base)
		return;
	if (base < kend && kbase < end) {
		if (base < kbase)
			map_range(base, kbase, perm);
		if (kend < end)
			map_range(kend, end, perm);
		return;
	}
	map_range(base, end, perm);
}

static u64 region_perm(u32 type, bool *mapped)
{
	*mapped = true;
	switch (type) {
	case BOOT_MEM_USABLE:
	case BOOT_MEM_LOADER:
		return MAP_RW;
	case BOOT_MEM_ACPI_RECLAIM:
	case BOOT_MEM_ACPI_NVS:
		return MAP_R;
	default:
		*mapped = false;
		return 0;
	}
}

static const char *state(bool supported, u64 enabled)
{
	if (!supported)
		return "unsupported";
	return enabled ? "on" : "OFF";
}

static void halt(const char *why)
{
	kprintf("MMU:    %s, halting\n", why);
	for (;;)
		__asm__ volatile("cli; hlt");
}

void x86_mmu_init(const struct boot_info *bi)
{
	u32 a, b, c, d;
	u64 cr0, cr4;

	if (!x86_mem_ready())
		halt("no page allocator");

	cpuid(CPUID_EXT_FEATURES, 0, &a, &b, &c, &d);
	bool has_nx = d & CPUID_EXT_EDX_NX;

	cpuid(CPUID_STRUCT_FEATURES, 0, &a, &b, &c, &d);
	bool has_smep = b & CPUID_7_EBX_SMEP, has_smap = b & CPUID_7_EBX_SMAP;
	bool has_umip = c & CPUID_7_ECX_UMIP;

	__asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
	levels = cr4 & CR4_LA57 ? 5 : 4;
	nx_bit = has_nx ? PTE_NX : 0;
	root = new_table();
	if (!root)
		halt("no page for the top-level table");

	/* The kernel image, part by part; the guard page below the stack stays unmapped. */
	map_range((u64)(uptr)kernel_start, (u64)(uptr)kernel_rodata_start, MAP_RX);
	map_range((u64)(uptr)kernel_rodata_start, (u64)(uptr)kernel_data_start, MAP_R);
	map_range((u64)(uptr)kernel_data_start, (u64)(uptr)boot_stack_guard, MAP_RW);
	map_range((u64)(uptr)boot_stack_bottom, (u64)(uptr)kernel_end, MAP_RW);

	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];
		bool mapped;
		u64 perm = region_perm(r->type, &mapped);

		if (mapped)
			map_ram(r->base, r->base + r->size, perm);
	}
	/* The framebuffer and nothing past it (stride is already in bytes): a larger mapping
	 * would reach other devices' registers, which their drivers then cannot map. */
	if (bi->fb.format != BOOT_FB_NONE)
		map_range(bi->fb.base, bi->fb.base + (u64)bi->fb.stride * bi->fb.height, MAP_RW);
	if (out_of_pages)
		halt("out of pages for the page tables");
	if (overlap)
		halt("overlapping mappings");

	/* NXE must be on before tables with the NX bit are used (else it is reserved). */
	if (has_nx)
		wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_NXE);
	/* Loading CR3 also flushes the old translations (Intel SDM Vol. 3A, 4.10.4.1). */
	__asm__ volatile("movq %0, %%cr3" : : "r"((u64)(uptr)root) : "memory");
	/*
	 * Only now SMEP and SMAP: the firmware's mapping may mark pages user-accessible,
	 * which these would forbid the kernel; the kernel's tables have no user pages.
	 */
	__asm__ volatile("movq %%cr0, %0" : "=r"(cr0));
	__asm__ volatile("movq %0, %%cr0" : : "r"(cr0 | CR0_WP));
	cr4 |= (has_smep ? CR4_SMEP : 0) | (has_smap ? CR4_SMAP : 0) | (has_umip ? CR4_UMIP : 0);
	__asm__ volatile("movq %0, %%cr4" : : "r"(cr4) : "memory");
	smap_on = has_smap;

	kprintf("MMU:    own %d-level page tables; code read-only, data not executable, "
		"page 0 and stack guard unmapped\n",
		levels);
	/* Report what the registers now hold, not what was intended. */
	u64 efer = rdmsr(MSR_EFER);

	__asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
	kprintf("        NX %s, SMEP %s, SMAP %s, UMIP %s\n", state(has_nx, efer & EFER_NXE),
		state(has_smep, cr4 & CR4_SMEP), state(has_smap, cr4 & CR4_SMAP),
		state(has_umip, cr4 & CR4_UMIP));

	usize freed = x86_mem_release_firmware();

	kprintf("Pages:  %lu firmware pages released; %lu free\n", (unsigned long)freed,
		(unsigned long)pmm_free_count());
}

bool x86_mmu_map_device(u64 base, u64 size)
{
	u64 end = (base + size + PAGE_4K - 1) & ~(PAGE_4K - 1);

	if (!root || spaces)
		return false;
	for (u64 a = base & ~(PAGE_4K - 1); a < end && !out_of_pages && !overlap; a += PAGE_4K) {
		map_page(a, a, 1, MAP_DEVICE);
		__asm__ volatile("invlpg (%0)" : : "r"(a) : "memory");
	}
	return !out_of_pages && !overlap;
}

u64 x86_mmu_kernel_root(void)
{
	return (u64)(uptr)root;
}

/* Whether va is mapped (by a page of any size) in the kernel's tables. */
static bool is_mapped(u64 va)
{
	const u64 *t = root;

	for (int level = levels; level >= 1; level--) {
		u64 e = t[pt_index(va, level)];

		if (!(e & PTE_PRESENT))
			return false;
		if (level == 1 || ((level == 2 || level == 3) && (e & PTE_LARGE)))
			return true;
		t = (const u64 *)(uptr)(e & PTE_ADDR_MASK);
	}
	return false;
}

bool x86_mmu_map_firmware(u64 base, u64 size)
{
	u64 end = (base + size + PAGE_4K - 1) & ~(PAGE_4K - 1);

	if (!root || end < base || spaces)
		return false;
	for (u64 a = base & ~(PAGE_4K - 1); a < end && !out_of_pages && !overlap; a += PAGE_4K) {
		if (is_mapped(a))
			continue;
		map_page(a, a, 1, MAP_R);
		__asm__ volatile("invlpg (%0)" : : "r"(a) : "memory");
	}
	return !out_of_pages && !overlap;
}

/*
 * User address spaces (include/arch.h). A space is a top-level table of its own. The
 * user region [USER_BASE, USER_BASE + USER_SIZE) is one entry of a table at level 3 (1
 * GiB), which shares upper entries with the kernel's identity map; so the tables on the
 * path from the top down to that entry are copies of the kernel's (still pointing to the
 * kernel's lower tables, all of them supervisor-only), and only the user region below
 * them belongs to the space. Paths to user pages carry the user bit at every level; the
 * kernel's own leaf entries never do, so the kernel stays out of the program's reach.
 */
#define USER_LEVEL 3 /* level whose entry covers the whole user region */
#define PTE_TABLE  (PTE_PRESENT | PTE_WRITABLE | PTE_USER)

STATIC_ASSERT(USER_SIZE == (1ull << 30) && (USER_BASE & (USER_SIZE - 1)) == 0,
	      "the user region must be exactly one 1 GiB entry");

static u64 *table_of(u64 e)
{
	return (u64 *)(uptr)(e & PTE_ADDR_MASK);
}

static void space_free(uptr space);

uptr arch_mmu_space_create(u32 asid)
{
	(void)asid; /* no PCIDs yet: switching spaces flushes the non-global TLB entries */
	u64 *top = new_table();

	if (!top)
		return 0;
	memcpy(top, root, PMM_PAGE_SIZE);

	/* Copy the kernel's tables down to the user region's entry, which must be free. */
	u64 *mine = top;
	const u64 *kernel = root;

	for (int level = levels; level > USER_LEVEL; level--) {
		unsigned int i = pt_index(USER_BASE, level);
		u64 *copy = new_table();

		if (!copy) {
			space_free((uptr)top);
			return 0;
		}
		if (kernel && (kernel[i] & PTE_PRESENT)) {
			if (kernel[i] & PTE_LARGE) {
				pmm_free_page((uptr)copy);
				space_free((uptr)top);
				return 0;
			}
			kernel = table_of(kernel[i]);
			memcpy(copy, kernel, PMM_PAGE_SIZE);
		} else {
			kernel = NULL;
		}
		mine[i] = (u64)(uptr)copy | PTE_TABLE;
		mine = copy;
	}
	if (mine[pt_index(USER_BASE, USER_LEVEL)] & PTE_PRESENT) {
		/* The kernel maps something in the user region (RAM above 256 GiB): refuse. */
		mine[pt_index(USER_BASE, USER_LEVEL)] = 0; /* the kernel's, not ours to free */
		space_free((uptr)top);
		return 0;
	}
	spaces++;
	return (uptr)top;
}

/* The space's table at USER_LEVEL (holding the user region's entry), or NULL. */
static u64 *user_level_table(uptr space)
{
	u64 *t = (u64 *)space;

	for (int level = levels; level > USER_LEVEL && t; level--) {
		u64 e = t[pt_index(USER_BASE, level)];

		t = (e & PTE_PRESENT) ? table_of(e) : NULL;
	}
	return t;
}

/* Free a space's own tables: the user region's, the copied path and the top table;
 * never the kernel's. Its pages must be unmapped first. */
static void space_free(uptr space)
{
	u64 *ul = user_level_table(space);
	u64 *path[5];
	int n = 0;

	if (ul) {
		u64 *e = &ul[pt_index(USER_BASE, USER_LEVEL)];

		if ((*e & PTE_PRESENT) && !(*e & PTE_LARGE)) {
			u64 *l2 = table_of(*e);

			for (unsigned int i = 0; i < PT_ENTRIES; i++)
				if (l2[i] & PTE_PRESENT)
					pmm_free_page((uptr)table_of(l2[i]));
			pmm_free_page((uptr)l2);
		}
		*e = 0;
	}
	const u64 *t = (const u64 *)space, *kernel = root;

	for (int level = levels; level > USER_LEVEL && t; level--) {
		unsigned int i = pt_index(USER_BASE, level);

		kernel = (kernel && (kernel[i] & PTE_PRESENT)) ? table_of(kernel[i]) : NULL;
		if (!(t[i] & PTE_PRESENT) || table_of(t[i]) == kernel)
			break;
		path[n++] = table_of(t[i]);
		t = table_of(t[i]);
	}
	while (n > 0)
		pmm_free_page((uptr)path[--n]);
	pmm_free_page(space);
}

void arch_mmu_space_destroy(uptr space)
{
	if (!space)
		return;
	space_free(space);
	spaces--;
}

bool arch_mmu_map_user(uptr space, u64 va, u64 pa, enum arch_user_perm perm)
{
	u64 *ul = user_level_table(space);

	/* Only page-aligned addresses inside the user region; never a kernel address. */
	if (!ul || (va & (PAGE_4K - 1)) || (pa & (PAGE_4K - 1)) || va < USER_BASE ||
	    va - USER_BASE >= USER_SIZE)
		return false;
	u64 *t = ul;

	for (int level = USER_LEVEL; level > 1; level--) {
		u64 *e = &t[pt_index(va, level)];

		if (!(*e & PTE_PRESENT)) {
			u64 *next = new_table();

			if (!next)
				return false;
			*e = (u64)(uptr)next | PTE_TABLE;
		}
		t = table_of(*e);
	}
	u64 *leaf = &t[pt_index(va, 1)];

	if (*leaf & PTE_PRESENT)
		return false;
	/* Code: read and execute, never written. Data: read and write, never executed. */
	*leaf =
	    pa | PTE_PRESENT | PTE_USER | (perm == ARCH_USER_CODE ? 0 : (PTE_WRITABLE | nx_bit));
	return true;
}

void arch_mmu_unmap_user(uptr space, u64 va)
{
	u64 *t = user_level_table(space);

	if (!t || va < USER_BASE || va - USER_BASE >= USER_SIZE)
		return;
	for (int level = USER_LEVEL; level > 1 && t; level--) {
		u64 e = t[pt_index(va, level)];

		t = (e & PTE_PRESENT) ? table_of(e) : NULL;
	}
	if (t) {
		t[pt_index(va, 1)] = 0;
		__asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
	}
}

bool x86_mmu_smap_on(void)
{
	return smap_on;
}
