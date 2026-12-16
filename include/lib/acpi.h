/*
 * Project: OS-001
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * Finding and checking ACPI tables (lib/acpi.c), for every architecture: the root
 * pointer, the root table and the tables it lists, and the two tables a 64-bit ARM
 * machine needs first: its serial port (SPCR), its interrupt controller (MADT) and its
 * timer (GTDT).
 */

#ifndef OS001_LIB_ACPI_H
#define OS001_LIB_ACPI_H

#include "compiler.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Tables larger than this are refused (the largest real ones are DSDTs of some 100 KiB). */
#define ACPI_TABLE_MAX_LENGTH 0x100000u

/* Every system description table starts with this header (ACPI 6.5, 5.2.6). */
struct acpi_sdt_header {
	char signature[4];
	u32 length;
	u8 revision;
	u8 checksum; /* over the whole table */
	char oem_id[6];
	char oem_table_id[8];
	u32 oem_revision;
	u32 creator_id;
	u32 creator_revision;
} ATTR_PACKED;

/*
 * Makes [addr, addr + len) readable before it is read: the x86_64 kernel maps firmware
 * memory on demand. NULL where all of it can be read already.
 */
typedef bool (*acpi_map_fn)(u64 addr, u64 len);

/* The root table, once checked. */
struct acpi_root {
	u8 revision;	 /* of the root pointer: 0 for ACPI 1.0, 2 for 2.0 and later */
	char oem_id[7];	 /* firmware maker, printable, NUL-terminated */
	bool xsdt;	 /* XSDT (64-bit entries) rather than RSDT (32-bit) */
	u64 table;	 /* the root table's address */
	u32 count;	 /* tables it lists */
	acpi_map_fn map; /* as passed to acpi_root_init */
};

/*
 * Check the root pointer (5.2.5.3) at rsdp and the root table it names (XSDT on ACPI 2.0
 * and later, else the RSDT). Returns false with a reason in *why if either is bad.
 */
bool acpi_root_init(u64 rsdp, acpi_map_fn map, struct acpi_root *root, const char **why);

/* The table at addr if its length and checksum are good; else NULL. */
const struct acpi_sdt_header *acpi_table_at(u64 addr, acpi_map_fn map);

/* The root table's entry i (0 <= i < count), checked as acpi_table_at; else NULL. */
const struct acpi_sdt_header *acpi_table(const struct acpi_root *root, u32 i);

/* The first good table with this signature and at least min_length bytes; else NULL. */
const struct acpi_sdt_header *acpi_find(const struct acpi_root *root, const char *signature,
					u32 min_length);

/*
 * The DSDT the FADT names (ACPI 6.5, 5.2.9: X_DSDT, or DSDT if that is 0), checked as
 * acpi_table_at and with the signature "DSDT"; else NULL.
 */
const struct acpi_sdt_header *acpi_dsdt(const struct acpi_root *root);

/*
 * The next good Secondary System Description Table (SSDT: more AML, ACPI 6.5, 5.2.11.2)
 * at or after root entry *index, *index moved past it; NULL when there is none. Start
 * with *index = 0. Firmware may define devices there as well as in the DSDT.
 */
const struct acpi_sdt_header *acpi_next_ssdt(const struct acpi_root *root, u32 *index);

/* Serial Port Console Redirection table (Microsoft SPCR specification, revision 2). */
#define ACPI_SPCR_MIN_LENGTH 80u
#define ACPI_SPCR_PL011	     0x03u /* interface types */
#define ACPI_SPCR_SBSA_32BIT 0x0du
#define ACPI_SPCR_SBSA	     0x0eu
#define ACPI_SPACE_MEMORY    0u	       /* Generic Address Structure spaces (ACPI 5.2.3.2) */
#define ACPI_SPCR_IRQ_GIC    (1u << 3) /* interrupt type: an ARM GIC interrupt */

struct acpi_spcr {
	u8 interface_type;
	u8 space; /* address space of base: ACPI_SPACE_MEMORY for MMIO */
	u64 base;
	bool has_gsiv; /* the interrupt is a GIC interrupt: */
	u32 gsiv;      /* its number */
};

/* Read the serial port from an SPCR table (already checked); false if it is too short. */
bool acpi_spcr(const struct acpi_sdt_header *spcr, struct acpi_spcr *out);

/* The GIC from a MADT ("APIC", ACPI 6.5, 5.2.12): structures 0x0b-0x0e. */
#define ACPI_MADT_MIN_LENGTH 44u

struct acpi_gic {
	u8 version;	 /* from the distributor entry: 0 if unspecified, else 1-4 */
	u64 dist_base;	 /* distributor (GICD) */
	u64 cpu_base;	 /* CPU interface (GICC) of the first enabled CPU; GICv1/v2 only */
	u64 redist_base; /* first redistributor range (GICR); GICv3/v4 only, else 0 */
	u32 cpus;	 /* enabled CPU interfaces */
};

/*
 * Read the GIC from a MADT (already checked). Every structure must lie inside the table;
 * the walk stops at the first one that does not. False if there is no distributor or no
 * enabled CPU interface.
 */
bool acpi_madt_gic(const struct acpi_sdt_header *madt, struct acpi_gic *out);

/* Generic Timer Description Table (ACPI 6.5, 5.2.25). */
#define ACPI_GTDT_MIN_LENGTH 80u       /* through the EL2 timer's flags */
#define ACPI_GTDT_EDGE	     (1u << 0) /* timer flags: edge-triggered (else level) */
#define ACPI_GTDT_ACTIVE_LOW (1u << 1)

struct acpi_gtdt {
	u32 el1_ns_gsiv;  /* the non-secure EL1 physical timer's interrupt, the kernel's */
	u32 el1_ns_flags; /* ACPI_GTDT_EDGE, ACPI_GTDT_ACTIVE_LOW */
	u32 virt_gsiv;	  /* the virtual timer's interrupt */
};

/* Read the timers' interrupts from a GTDT (already checked); false if it is too short. */
bool acpi_gtdt(const struct acpi_sdt_header *gtdt, struct acpi_gtdt *out);

/*
 * PCI Express memory mapped configuration table (MCFG, PCI Firmware Specification 3.3,
 * 4.1.2): a 44-byte header, then one 16-byte entry per PCI segment's range of buses.
 */
#define ACPI_MCFG_MIN_LENGTH 44u

struct acpi_mcfg {
	u64 base; /* bus b's 1 MiB of configuration space is at base + (b << 20) */
	u8 bus_start, bus_end;
};

/*
 * Read the entry for PCI segment 0 from an MCFG (already checked). Entries that are not
 * 1 MiB aligned, have a zero base, or end below their start bus are skipped; false if no
 * usable entry lies inside the table.
 */
bool acpi_mcfg(const struct acpi_sdt_header *mcfg, struct acpi_mcfg *out);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_ACPI_H */
