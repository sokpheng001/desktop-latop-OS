/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * What the kernel reads from the ACPI tables (arch/x86_64/acpi.c): the interrupt
 * controllers in the MADT and the PCI Express configuration space in the MCFG.
 */

#ifndef OS001_ARCH_X86_64_ACPI_H
#define OS001_ARCH_X86_64_ACPI_H

#include "types.h"

#ifndef __ASSEMBLY__

#define ACPI_MAX_IOAPICS 8
#define ACPI_ISA_IRQS	 16

/* Interrupt input flags (ACPI 6.5, Table 5.50, MPS INTI flags). */
#define ACPI_IRQ_ACTIVE_LOW (1u << 0)
#define ACPI_IRQ_LEVEL	    (1u << 1)

struct acpi_ioapic {
	u8 id;
	u64 address;  /* physical address of its registers */
	u32 gsi_base; /* first global system interrupt it serves */
};

struct acpi_info {
	u8 revision;	 /* ACPI revision of the root pointer: 0 for 1.0, 2 for 2.0 and later */
	char oem_id[7];	 /* firmware maker, from the root pointer, NUL-terminated */
	u32 cpus;	 /* enabled processors in the MADT */
	bool legacy_pic; /* the MADT says the board has 8259A PICs */
	int nioapics;
	struct acpi_ioapic ioapics[ACPI_MAX_IOAPICS];
	/* ISA IRQ n arrives at isa_gsi[n] with isa_flags[n] (identity, edge, active high
	 * unless the MADT overrides it). */
	u32 isa_gsi[ACPI_ISA_IRQS];
	u32 isa_flags[ACPI_ISA_IRQS];
	/* PCI Express configuration space (MCFG) of PCI segment 0, if the firmware has one:
	 * bus b's configuration space is the 1 MiB at pci_ecam + (b << 20). */
	bool has_pci_ecam;
	u64 pci_ecam;
	u8 pci_bus_start;
	u8 pci_bus_end;
};

/*
 * Reads the tables from the root pointer at rsdp, checking the signature, length and
 * checksum of every table before using it. Returns false (with a reason in *why) if
 * there are no usable tables or no MADT.
 */
bool acpi_init(u64 rsdp, struct acpi_info *info, const char **why);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_ACPI_H */
