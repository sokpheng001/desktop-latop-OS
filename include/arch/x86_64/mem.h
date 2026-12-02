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

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_MEM_H */
