/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * What the kernel reads from ACPI Machine Language (lib/aml.c): the sleep type values of
 * the \_S5 (soft off) object, which switching the machine off needs, and the registers
 * and interrupt of simple memory-mapped devices (their _HID and _CRS).
 */

#ifndef OS001_LIB_AML_H
#define OS001_LIB_AML_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Look in the AML byte code aml (len bytes: a DSDT or SSDT body, after its header) for
 * the definition Name (_S5_, Package () {a, b, ...}) and return its first two values in
 * *typ_a and *typ_b (both a if the package has only one). The AML comes from firmware and
 * is not trusted: nothing past len is read, and values that do not fit the 3-bit
 * SLP_TYP field are refused. Returns false if there is no usable \_S5.
 */
bool aml_find_s5(const u8 *aml, u32 len, u8 *typ_a, u8 *typ_b);

/* A device's registers and interrupt from its _CRS. */
struct aml_mmio_device {
	u64 base;
	u64 size;
	u32 gsiv; /* its interrupt (GSI), if has_irq */
	bool has_irq;
	bool has_cca;  /* the device has Name (_CCA, constant) (ACPI 6.5, 6.2.17)... */
	bool coherent; /* ...saying its DMA is cache-coherent (1) or not (0) */
};

/*
 * Find the devices whose Name (_HID, ...) or Name (_CID, ...) is hid, as a string or in
 * EISA form (EISAID ("PNP0D10"); a _CID may be a package of IDs), with a Name (_CRS,
 * Buffer) of the same device (anywhere in its body, never a nested device's; without a
 * Device around the ID, the next _CRS before another _HID) holding a Memory32Fixed
 * register range and optionally an Extended Interrupt; store up to max of them in out.
 * A device is counted once even if its _HID and _CID both match. The same untrusted-input rules as
 * above: nothing past len is read, and a _CRS that does not parse is skipped. Returns how many were
 * found (may be more than max).
 */
int aml_find_mmio_devices(const u8 *aml, u32 len, const char *hid, struct aml_mmio_device *out,
			  int max);

/* A memory window of a PCI host bridge: CPU address = PCI address + translation. */
struct aml_window {
	u64 base, size;	 /* PCI addresses */
	u64 translation; /* added to reach the CPU's */
};

/*
 * Find the memory windows of the PCI host bridges: every Device with Name (_HID,
 * "PNP0A08") (PCI Express) or "PNP0A03" (PCI), and its own Name (_CRS, Buffer) (not one
 * of a device nested inside it), reading its Word, DWord and QWord Address Space
 * descriptors of the memory type (ACPI 6.5, 6.4.3.5). Same untrusted-input rules as
 * above; a _CRS that is a method, not a buffer, gives nothing. Returns how many windows
 * were found (may be more than max).
 */
int aml_find_pci_windows(const u8 *aml, u32 len, struct aml_window *out, int max);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_AML_H */
