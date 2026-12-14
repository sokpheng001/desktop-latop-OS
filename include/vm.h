/*
 * Project: OS-001
 * Date: 2026-11-26
 * Authors: kwan, oda, sokpheng001
 *
 * Virtual memory: the kernel's address space.
 */

#ifndef OS001_VM_H
#define OS001_VM_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Map all RAM (cached) and the board's device registers (uncached) at their physical
 * addresses and turn on the MMU. Call after mem_init, which starts the page allocator
 * the page tables come from.
 */
void vm_init(void);

/*
 * Map screen memory outside RAM (such as the Pi's framebuffer in GPU memory) for the
 * kernel: uncached, writes combined, never executed. Call while setting up devices,
 * before any program starts. Returns false if it cannot be mapped.
 */
bool vm_map_framebuffer(uptr base, usize size);

/*
 * Map device registers outside the board's device window (such as a PCI Express
 * configuration space above RAM) for the kernel: uncached, strictly ordered, never
 * executed. Same rules as vm_map_framebuffer; false if any page is already mapped.
 */
bool vm_map_device(uptr base, usize size);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_VM_H */
