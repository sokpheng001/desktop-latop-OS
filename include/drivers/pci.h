/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * PCI and PCI Express devices found through the memory-mapped configuration space
 * (ECAM) (drivers/pci/pci.c).
 */

#ifndef OS001_DRIVERS_PCI_H
#define OS001_DRIVERS_PCI_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Most devices (functions) recorded by one scan. */
#define PCI_MAX_DEVICES 64

/* Class codes (PCI Code and ID Assignment Specification 1.11, chapter 1). */
#define PCI_CLASS_STORAGE    0x01
#define PCI_SUBCLASS_SATA    0x06
#define PCI_PROGIF_AHCI	     0x01
#define PCI_SUBCLASS_NVME    0x08
#define PCI_CLASS_BRIDGE     0x06
#define PCI_SUBCLASS_PCI_PCI 0x04

struct pci_dev {
	u8 bus, dev, func;
	u16 vendor, device;
	u8 class_code, subclass, prog_if;
	uptr config; /* address of its 4 KiB configuration space */
};

/*
 * Configuration space of buses bus_start..bus_end at base (bus b at base + (b << 20)).
 * map(addr, size) must make device memory readable and writable by the kernel, and is
 * called for one bus at a time, only for the buses actually scanned.
 */
struct pci_ecam {
	u64 base;
	u8 bus_start, bus_end;
	bool (*map)(u64 addr, u64 size);
};

/*
 * Scan from bus_start, following PCI-to-PCI bridges to the buses behind them (each bus
 * at most once, only inside the range). Records up to max devices in out and returns
 * how many were found, or -1 if a bus could not be mapped.
 */
int pci_scan(const struct pci_ecam *ecam, struct pci_dev *out, int max);

/*
 * For machines whose firmware set nothing up (a kernel started straight from a device
 * tree): number every bridge's buses from bus_start and place every memory BAR inside
 * the host bridge's 32-bit memory window [mem_base, mem_base + mem_size), whose PCI
 * addresses must equal the CPU's. Bridges forward that memory; endpoints are left with
 * decoding and bus mastering off for their drivers. Call before pci_scan. Returns the
 * number of buses given to bridges, or -1 with a reason in *why.
 */
int pci_assign(const struct pci_ecam *ecam, u64 mem_base, u64 mem_size, const char **why);

/* Read and write a 32-bit configuration register at a 4-byte aligned offset below 4096. */
u32 pci_read32(const struct pci_dev *d, u32 offset);
void pci_write32(const struct pci_dev *d, u32 offset, u32 value);

/* Short name of a device's class ("SATA (AHCI)", "PCI bridge", ...). */
const char *pci_class_name(const struct pci_dev *d);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_PCI_H */
