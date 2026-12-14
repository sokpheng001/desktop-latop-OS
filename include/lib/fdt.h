/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Flattened Devicetree (DTB) reader: just what the kernel needs at boot.
 */

#ifndef OS001_LIB_FDT_H
#define OS001_LIB_FDT_H

#include "types.h"

#ifndef __ASSEMBLY__

struct fdt_mem_region {
	u64 base;
	u64 size;
};

/* Most interrupt specifier cells kept per device (GIC bindings use three). */
#define FDT_MAX_IRQ_CELLS 3

/* A device node: its first "reg" entry and the cells of its first "interrupts" entry. */
struct fdt_device {
	u64 base;
	u64 size;
	u32 irq[FDT_MAX_IRQ_CELLS]; /* raw cells; their meaning belongs to the interrupt controller
				     */
	u32 irq_cells;		    /* cells stored in irq (0 if the node has no interrupts) */
	/* The node's "ranges" (NULL if none) and the cell sizes needed to read it. */
	const u8 *ranges;
	u32 ranges_len;
	u32 child_addr_cells, child_size_cells, parent_addr_cells;
};

/*
 * One window of a PCI host bridge (IEEE Std 1275-1994 PCI Bus Binding, 2.2.1.1, as
 * Linux's and QEMU's device trees use it): the space from bits 25:24 of the PCI
 * address's first cell, prefetchable from bit 30.
 */
#define FDT_PCI_SPACE_IO    1u
#define FDT_PCI_SPACE_MEM32 2u
#define FDT_PCI_SPACE_MEM64 3u

struct fdt_pci_range {
	u32 space; /* FDT_PCI_SPACE_*, or 0 for configuration space */
	bool prefetch;
	u64 pci_addr, cpu_addr, size;
};

/* True if blob starts with a DTB header of a version this reader understands. */
bool fdt_valid(const void *blob);

/* Size of the whole DTB in bytes (0 if invalid). */
u32 fdt_total_size(const void *blob);

/*
 * Collect the RAM ranges from every /memory node's "reg" property into out (at most
 * max entries). Returns the number of ranges found, or -1 if the DTB is malformed.
 */
int fdt_memory_regions(const void *blob, struct fdt_mem_region *out, int max);

/*
 * Collect the memory reservation block (/memreserve/ entries: RAM the loader or
 * firmware keeps for itself) into out (at most max entries). Returns the number of
 * entries in the DTB, which may exceed max, or -1 if the DTB is malformed.
 */
int fdt_reserved_regions(const void *blob, struct fdt_mem_region *out, int max);

/*
 * Collect every enabled node (status absent, "okay" or "ok") whose "compatible" list
 * contains compat and that has a "reg" property, in DTB order, into out (at most max
 * entries). Returns the number of such nodes, which may exceed max, or -1 if the DTB
 * is malformed.
 */
int fdt_find_compatible(const void *blob, const char *compat, struct fdt_device *out, int max);

/*
 * Read the windows of a PCI host bridge found by fdt_find_compatible from its "ranges"
 * (three PCI address cells, then the parent's address cells, then the size cells) into
 * out (at most max). Returns how many entries the property has, which may exceed max, or
 * -1 if it is missing, has other cell sizes, or does not divide into whole entries.
 */
int fdt_pci_ranges(const struct fdt_device *d, struct fdt_pci_range *out, int max);

/*
 * Find the property name of the /chosen node (spec 3.6), such as "rng-seed", the random
 * seed a boot loader may pass. Returns a pointer to its value inside blob (so the
 * caller can wipe a secret in place) and sets *len, or returns NULL if blob is not a
 * valid DTB, has no such property, or is malformed before it is found.
 */
u8 *fdt_chosen_property(void *blob, const char *name, u32 *len);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_FDT_H */
