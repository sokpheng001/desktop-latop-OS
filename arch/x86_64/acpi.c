/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI table reading (ACPI Specification 6.5, chapter 5): the root pointer (RSDP), the
 * root table (XSDT, or the RSDT on ACPI 1.0), the Multiple APIC Description Table
 * (MADT) and the PCI Express memory mapped configuration table (MCFG, from the PCI
 * Firmware Specification 3.2, 4.1.2). The tables come from the firmware, so nothing in them is
 * trusted: each is mapped read-only, and its signature, length and checksum are checked before any
 * field is used; every MADT entry must lie inside the table.
 */

#include "arch/x86_64/acpi.h"
#include "arch/x86_64/mem.h"
#include "compiler.h"

/* Root pointer (5.2.5.3). */
#define RSDP_V1_LENGTH 20u
#define RSDP_V2_LENGTH 36u

struct rsdp {
	char signature[8]; /* "RSD PTR " */
	u8 checksum;	   /* over the first 20 bytes */
	char oem_id[6];
	u8 revision;
	u32 rsdt_address;
	u32 length; /* revision 2 and later */
	u64 xsdt_address;
	u8 extended_checksum; /* over the whole structure */
	u8 reserved[3];
} ATTR_PACKED;

/* Every system description table starts with this header (5.2.6). */
struct sdt_header {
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

/* MADT (5.2.12): header, then the local APIC address and flags, then entries. */
#define MADT_FIXED_LENGTH    44u
#define MADT_FLAG_PCAT	     (1u << 0) /* dual 8259A PICs present */
#define MADT_LOCAL_APIC	     0
#define MADT_IO_APIC	     1
#define MADT_OVERRIDE	     2
#define MADT_LOCAL_X2APIC    9
#define LAPIC_ENABLED	     (1u << 0)
#define LAPIC_ONLINE_CAPABLE (1u << 1)

/* MPS INTI flags (Table 5.50): polarity bits 1:0, trigger mode bits 3:2. */
#define INTI_POLARITY_MASK 0x3u
#define INTI_ACTIVE_LOW	   0x3u
#define INTI_TRIGGER_MASK  0xcu
#define INTI_LEVEL	   0xcu

/* MCFG: header, 8 reserved bytes, then one 16-byte entry per PCI segment's range of
 * buses: base address (u64), segment (u16), start and end bus (u8 each), reserved. */
#define MCFG_FIXED_LENGTH 44u
#define MCFG_ENTRY_LENGTH 16u
#define ECAM_BUS_SHIFT	  20 /* each bus has 1 MiB of configuration space */

/* Tables larger than this are refused (a MADT is a few hundred bytes). */
#define TABLE_MAX_LENGTH 0x100000u

static u8 sum(const void *p, u32 len)
{
	const u8 *b = p;
	u8 s = 0;

	for (u32 i = 0; i < len; i++)
		s = (u8)(s + b[i]);
	return s;
}

static bool same(const char *a, const char *b, int n)
{
	for (int i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static u16 rd16(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static u32 rd32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

/* Maps a table, checks its header, then maps and checks all of it. NULL if bad. */
static const struct sdt_header *table_at(u64 addr)
{
	if (!addr || !x86_mmu_map_firmware(addr, sizeof(struct sdt_header)))
		return NULL;
	const struct sdt_header *h = (const struct sdt_header *)(uptr)addr;
	u32 len = h->length;

	if (len < sizeof(*h) || len > TABLE_MAX_LENGTH || !x86_mmu_map_firmware(addr, len))
		return NULL;
	return sum(h, len) == 0 ? h : NULL;
}

static void read_madt(const struct sdt_header *madt, struct acpi_info *info)
{
	const u8 *t = (const u8 *)madt;
	u32 off = MADT_FIXED_LENGTH;

	info->legacy_pic = rd32(t + 40) & MADT_FLAG_PCAT;
	while (off + 2 <= madt->length) {
		u8 type = t[off], len = t[off + 1];
		const u8 *e = t + off;

		if (len < 2 || off + len > madt->length)
			break; /* malformed: stop rather than read past the table */
		if (type == MADT_LOCAL_APIC && len >= 8) {
			if (rd32(e + 4) & LAPIC_ENABLED)
				info->cpus++;
		} else if (type == MADT_LOCAL_X2APIC && len >= 16) {
			if (rd32(e + 8) & LAPIC_ENABLED)
				info->cpus++;
		} else if (type == MADT_IO_APIC && len >= 12 && info->nioapics < ACPI_MAX_IOAPICS) {
			struct acpi_ioapic *io = &info->ioapics[info->nioapics++];

			io->id = e[2];
			io->address = rd32(e + 4);
			io->gsi_base = rd32(e + 8);
		} else if (type == MADT_OVERRIDE && len >= 10 && e[2] == 0 &&
			   e[3] < ACPI_ISA_IRQS) {
			u16 inti = rd16(e + 8);
			u32 flags = 0;

			if ((inti & INTI_POLARITY_MASK) == INTI_ACTIVE_LOW)
				flags |= ACPI_IRQ_ACTIVE_LOW;
			if ((inti & INTI_TRIGGER_MASK) == INTI_LEVEL)
				flags |= ACPI_IRQ_LEVEL;
			info->isa_gsi[e[3]] = rd32(e + 4);
			info->isa_flags[e[3]] = flags;
		}
		off += len;
	}
}

/* Takes the MCFG entry for segment 0. Entries that are not 1 MiB aligned or have their
 * end bus below their start bus are ignored. */
static void read_mcfg(const struct sdt_header *mcfg, struct acpi_info *info)
{
	const u8 *t = (const u8 *)mcfg;

	for (u32 off = MCFG_FIXED_LENGTH; off + MCFG_ENTRY_LENGTH <= mcfg->length;
	     off += MCFG_ENTRY_LENGTH) {
		const u8 *e = t + off;
		u64 base = rd32(e) | (u64)rd32(e + 4) << 32;
		u8 start = e[10], end = e[11];

		if (rd16(e + 8) != 0 || end < start || (base & ((1ul << ECAM_BUS_SHIFT) - 1)) ||
		    base == 0)
			continue;
		info->has_pci_ecam = true;
		info->pci_ecam = base;
		info->pci_bus_start = start;
		info->pci_bus_end = end;
		return;
	}
}

bool acpi_init(u64 rsdp_addr, struct acpi_info *info, const char **why)
{
	*info = (struct acpi_info){0};
	for (u32 i = 0; i < ACPI_ISA_IRQS; i++)
		info->isa_gsi[i] = i;

	if (!rsdp_addr || !x86_mmu_map_firmware(rsdp_addr, RSDP_V1_LENGTH)) {
		*why = "no root pointer from the loader";
		return false;
	}
	const struct rsdp *r = (const struct rsdp *)(uptr)rsdp_addr;

	if (!same(r->signature, "RSD PTR ", 8) || sum(r, RSDP_V1_LENGTH) != 0) {
		*why = "bad root pointer";
		return false;
	}
	info->revision = r->revision;
	for (int i = 0; i < 6; i++)
		info->oem_id[i] =
		    (r->oem_id[i] >= 0x20 && r->oem_id[i] < 0x7f) ? r->oem_id[i] : '?';

	/* ACPI 2.0 and later: the XSDT with 64-bit entries; else the RSDT with 32-bit ones. */
	u64 root_addr = r->rsdt_address;
	u32 entry_size = 4;

	if (r->revision >= 2) {
		if (!x86_mmu_map_firmware(rsdp_addr, RSDP_V2_LENGTH) ||
		    r->length < RSDP_V2_LENGTH || r->length > TABLE_MAX_LENGTH ||
		    !x86_mmu_map_firmware(rsdp_addr, r->length) || sum(r, r->length) != 0) {
			*why = "bad extended root pointer";
			return false;
		}
		if (r->xsdt_address) {
			root_addr = r->xsdt_address;
			entry_size = 8;
		}
	}
	const struct sdt_header *root = table_at(root_addr);

	if (!root || !same(root->signature, entry_size == 8 ? "XSDT" : "RSDT", 4)) {
		*why = "bad root table";
		return false;
	}
	const u8 *entries = (const u8 *)root + sizeof(*root);
	u32 n = (root->length - (u32)sizeof(*root)) / entry_size;

	bool madt = false, mcfg = false;

	for (u32 i = 0; i < n && !(madt && mcfg); i++) {
		u64 addr = rd32(entries + i * entry_size);

		if (entry_size == 8)
			addr |= (u64)rd32(entries + i * entry_size + 4) << 32;
		const struct sdt_header *t = table_at(addr);

		if (!t)
			continue;
		if (!madt && same(t->signature, "APIC", 4) && t->length >= MADT_FIXED_LENGTH) {
			read_madt(t, info);
			madt = true;
		} else if (!mcfg && same(t->signature, "MCFG", 4) &&
			   t->length >= MCFG_FIXED_LENGTH) {
			read_mcfg(t, info);
			mcfg = true;
		}
	}
	if (!madt) {
		*why = "no MADT";
		return false;
	}
	return true;
}
