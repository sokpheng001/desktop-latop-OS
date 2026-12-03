/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Physical memory setup on x86_64 PCs (arch/x86_64/mem.c).
 */

#ifndef OS001_ARCH_X86_64_MEM_H
#define OS001_ARCH_X86_64_MEM_H

#include "arch/x86_64/boot_info.h"

#ifndef __ASSEMBLY__

/* Starts the page allocator over the usable RAM in the loader's memory map. */
void x86_mem_init(const struct boot_info *bi);

/* Whether x86_mem_init started the page allocator. */
bool x86_mem_ready(void);

/* Frees the firmware's page tables and read-only mapped pages in usable RAM; call only
 * after the kernel's own page tables are loaded. Returns the number of pages freed. */
usize x86_mem_release_firmware(void);

/* Builds the kernel's page tables, turns on the CPU's protections and loads them
 * (arch/x86_64/mmu.c). Halts if it cannot. */
void x86_mmu_init(const struct boot_info *bi);

/* Maps device registers [base, base + size) uncached, writable, not executable, after
 * x86_mmu_init and before the first user address space. Returns false if it cannot. */
bool x86_mmu_map_device(u64 base, u64 size);

/* Makes the firmware data in [base, base + size) readable (read-only, not executable)
 * where it is not mapped yet; pages already mapped keep their mapping. */
bool x86_mmu_map_firmware(u64 base, u64 size);

/* Whether SMAP is on (the kernel then needs STAC/CLAC to touch user pages). */
bool x86_mmu_smap_on(void);

/* Physical address of the kernel's top-level page table (for CR3). */
u64 x86_mmu_kernel_root(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_MEM_H */
