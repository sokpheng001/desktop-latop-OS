/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * What the kernel reads from the ACPI tables (arch/x86_64/acpi.c): the interrupt
 * controllers in the MADT, the PCI Express configuration space in the MCFG, and how to
 * switch the machine off and restart it from the FADT and the DSDT.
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

/* Generic Address Structure address spaces (5.2.3.2) the kernel can use. */
#define ACPI_SPACE_MEMORY 0u
#define ACPI_SPACE_IO	  1u

/* Power control from the FADT (5.2.9) and the \_S5 object in the DSDT (7.4.2). */
struct acpi_power {
	bool reduced; /* hardware-reduced ACPI: sleep control register, no PM1 */
	u16 pm1a_cnt; /* PM1a and PM1b control blocks (I/O ports, 0 if none) */
	u16 pm1b_cnt;
	u64 sleep_control; /* hardware-reduced: sleep control register (memory or I/O) */
	u8 sleep_control_space;
	u32 smi_cmd;	/* SMI command port and the value that turns ACPI mode on */
	u8 acpi_enable; /* (0: the machine is always in ACPI mode) */
	bool s5_known;	/* \_S5 found: */
	u8 slp_typ_a;	/* the SLP_TYP values for soft off, PM1a and PM1b */
	u8 slp_typ_b;
	bool reset_known; /* the FADT's reset register (RESET_REG_SUP): */
	u8 reset_space;	  /* ACPI_SPACE_MEMORY or ACPI_SPACE_IO */
	u64 reset_addr;
	u8 reset_value;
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
	struct acpi_power power; /* zero if there is no FADT */
};

/*
 * Reads the tables from the root pointer at rsdp, checking the signature, length and
 * checksum of every table before using it. Returns false (with a reason in *why) if
 * there are no usable tables or no MADT.
 */
bool acpi_init(u64 rsdp, struct acpi_info *info, const char **why);

/*
 * Switch the machine off (ACPI S5) or restart it with the power information from
 * acpi_init. Interrupts are turned off first. They return only if the firmware gave no
 * way to do it or the machine did not react.
 */
void acpi_poweroff(const struct acpi_power *pw);
void acpi_reset(const struct acpi_power *pw);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_ACPI_H */
