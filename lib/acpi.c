/*
 * Project: Wyrm OS
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI table finding and checking (ACPI Specification 6.5, 5.2.5 and 5.2.6). The tables
 * come from the firmware, so nothing in them is trusted: the root pointer's signature,
 * length and checksums, and every table's length and checksum, are checked before any
 * other field is used, and no read goes past a checked length. The SPCR follows
 * Microsoft's Serial Port Console Redirection Table specification (revision 2), the
 * MADT's GIC structures ACPI 6.5, 5.2.12.14 to 5.2.12.17, the GTDT ACPI 6.5, 5.2.25.
 */

#include "lib/acpi.h"

/* Root pointer (5.2.5.3). */
#define RSDP_V1_LENGTH 20u
#define RSDP_V2_LENGTH 36u
#define RSDP_REVISION  15 /* offset of the revision byte */
#define RSDP_OEM_ID    9
#define RSDP_RSDT      16
#define RSDP_LENGTH    20
#define RSDP_XSDT      24
#define OEM_ID_LENGTH  6

/* SPCR fields. */
#define SPCR_INTERFACE 36
#define SPCR_BASE      40 /* Generic Address Structure: space, then the address at +4 */
#define SPCR_IRQ_TYPE  52
#define SPCR_GSIV      54

/* MADT structures for the GIC: type, length, then their fields. */
#define MADT_ENTRIES	44
#define MADT_GICC	0x0b
#define MADT_GICD	0x0c
#define MADT_GICR	0x0e
#define GICC_FLAGS	12
#define GICC_BASE	32
#define GICC_LENGTH_MIN 40u /* through the CPU interface's base address */
#define GICC_ENABLED	(1u << 0)
#define GICD_BASE	8
#define GICD_VERSION	20
#define GICD_LENGTH	24u
#define GICR_BASE	4
#define GICR_LENGTH	16u

/* FADT fields (5.2.9, Table 5.9). */
#define FADT_DSDT	40
#define FADT_X_DSDT	140
#define FADT_LEN_DSDT	44u
#define FADT_LEN_X_DSDT 148u

/* GTDT fields. */
#define GTDT_EL1_NS_GSIV  56
#define GTDT_EL1_NS_FLAGS 60
#define GTDT_VIRT_GSIV	  64

/* MCFG entries: base address, PCI segment, start and end bus (PCI Firmware 3.3, 4.1.2). */
#define MCFG_ENTRY_LENGTH 16u
#define MCFG_SEGMENT	  8
#define MCFG_BUS_START	  10
#define MCFG_BUS_END	  11
#define MCFG_BUS_SHIFT	  20 /* each bus has 1 MiB of configuration space */

static u8 sum(const u8 *p, u32 len)
{
	u8 s = 0;

	for (u32 i = 0; i < len; i++)
		s = (u8)(s + p[i]);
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

static u64 rd64(const u8 *p)
{
	return rd32(p) | ((u64)rd32(p + 4) << 32);
}

static bool readable(acpi_map_fn map, u64 addr, u64 len)
{
	return addr && addr + len > addr && (!map || map(addr, len));
}

const struct acpi_sdt_header *acpi_table_at(u64 addr, acpi_map_fn map)
{
	if (!readable(map, addr, sizeof(struct acpi_sdt_header)))
		return NULL;

	const struct acpi_sdt_header *h = (const struct acpi_sdt_header *)(uptr)addr;
	u32 len = h->length;

	if (len < sizeof(*h) || len > ACPI_TABLE_MAX_LENGTH || !readable(map, addr, len))
		return NULL;
	return sum((const u8 *)h, len) == 0 ? h : NULL;
}

bool acpi_root_init(u64 rsdp, acpi_map_fn map, struct acpi_root *root, const char **why)
{
	*root = (struct acpi_root){0};
	if (!readable(map, rsdp, RSDP_V1_LENGTH)) {
		*why = "no root pointer";
		return false;
	}

	const u8 *r = (const u8 *)(uptr)rsdp;

	if (!same((const char *)r, "RSD PTR ", 8) || sum(r, RSDP_V1_LENGTH) != 0) {
		*why = "bad root pointer";
		return false;
	}
	root->revision = r[RSDP_REVISION];
	for (int i = 0; i < OEM_ID_LENGTH; i++) {
		char c = (char)r[RSDP_OEM_ID + i];

		root->oem_id[i] = (c >= 0x20 && c < 0x7f) ? c : '?';
	}

	/* ACPI 2.0 and later: the XSDT with 64-bit entries; else the RSDT with 32-bit ones. */
	u64 table = rd32(r + RSDP_RSDT);

	if (root->revision >= 2) {
		u32 len;

		if (!readable(map, rsdp, RSDP_V2_LENGTH) ||
		    (len = rd32(r + RSDP_LENGTH)) < RSDP_V2_LENGTH || len > ACPI_TABLE_MAX_LENGTH ||
		    !readable(map, rsdp, len) || sum(r, len) != 0) {
			*why = "bad extended root pointer";
			return false;
		}
		if (rd64(r + RSDP_XSDT)) {
			table = rd64(r + RSDP_XSDT);
			root->xsdt = true;
		}
	}

	const struct acpi_sdt_header *t = acpi_table_at(table, map);

	if (!t || !same(t->signature, root->xsdt ? "XSDT" : "RSDT", 4)) {
		*why = "bad root table";
		return false;
	}
	root->table = table;
	root->count = (t->length - (u32)sizeof(*t)) / (root->xsdt ? 8u : 4u);
	root->map = map;
	return true;
}

const struct acpi_sdt_header *acpi_table(const struct acpi_root *root, u32 i)
{
	if (i >= root->count)
		return NULL;

	const u8 *e = (const u8 *)(uptr)root->table + sizeof(struct acpi_sdt_header);

	return acpi_table_at(root->xsdt ? rd64(e + 8 * i) : rd32(e + 4 * i), root->map);
}

const struct acpi_sdt_header *acpi_find(const struct acpi_root *root, const char *signature,
					u32 min_length)
{
	for (u32 i = 0; i < root->count; i++) {
		const struct acpi_sdt_header *t = acpi_table(root, i);

		if (t && same(t->signature, signature, 4) && t->length >= min_length)
			return t;
	}
	return NULL;
}

const struct acpi_sdt_header *acpi_next_ssdt(const struct acpi_root *root, u32 *index)
{
	while (*index < root->count) {
		const struct acpi_sdt_header *t = acpi_table(root, (*index)++);

		if (t && same(t->signature, "SSDT", 4) && t->length >= sizeof(*t))
			return t;
	}
	return NULL;
}

bool acpi_spcr(const struct acpi_sdt_header *spcr, struct acpi_spcr *out)
{
	const u8 *t = (const u8 *)spcr;

	*out = (struct acpi_spcr){0};
	if (spcr->length < ACPI_SPCR_MIN_LENGTH)
		return false;
	out->interface_type = t[SPCR_INTERFACE];
	out->space = t[SPCR_BASE];
	out->base = rd64(t + SPCR_BASE + 4);
	out->has_gsiv = t[SPCR_IRQ_TYPE] & ACPI_SPCR_IRQ_GIC;
	out->gsiv = out->has_gsiv ? rd32(t + SPCR_GSIV) : 0;
	return true;
}

bool acpi_madt_gic(const struct acpi_sdt_header *madt, struct acpi_gic *out)
{
	const u8 *t = (const u8 *)madt;
	bool dist = false;

	*out = (struct acpi_gic){0};
	if (madt->length < ACPI_MADT_MIN_LENGTH)
		return false;
	for (u32 off = MADT_ENTRIES; off + 2 <= madt->length;) {
		const u8 *e = t + off;
		u32 len = e[1];

		if (len < 2 || len > madt->length - off)
			break; /* a broken structure: nothing after it can be trusted */
		if (e[0] == MADT_GICC && len >= GICC_LENGTH_MIN &&
		    (rd32(e + GICC_FLAGS) & GICC_ENABLED)) {
			if (!out->cpus++)
				out->cpu_base = rd64(e + GICC_BASE);
		} else if (e[0] == MADT_GICD && len >= GICD_LENGTH && !dist) {
			out->dist_base = rd64(e + GICD_BASE);
			out->version = e[GICD_VERSION];
			dist = true;
		} else if (e[0] == MADT_GICR && len >= GICR_LENGTH && !out->redist_base) {
			out->redist_base = rd64(e + GICR_BASE);
		}
		off += len;
	}
	return dist && out->cpus;
}

bool acpi_gtdt(const struct acpi_sdt_header *gtdt, struct acpi_gtdt *out)
{
	const u8 *t = (const u8 *)gtdt;

	*out = (struct acpi_gtdt){0};
	if (gtdt->length < ACPI_GTDT_MIN_LENGTH)
		return false;
	out->el1_ns_gsiv = rd32(t + GTDT_EL1_NS_GSIV);
	out->el1_ns_flags = rd32(t + GTDT_EL1_NS_FLAGS);
	out->virt_gsiv = rd32(t + GTDT_VIRT_GSIV);
	return true;
}

bool acpi_mcfg(const struct acpi_sdt_header *mcfg, struct acpi_mcfg *out)
{
	const u8 *t = (const u8 *)mcfg;

	*out = (struct acpi_mcfg){0};
	for (u32 off = ACPI_MCFG_MIN_LENGTH; off + MCFG_ENTRY_LENGTH <= mcfg->length;
	     off += MCFG_ENTRY_LENGTH) {
		const u8 *e = t + off;
		u64 base = rd64(e);
		u8 start = e[MCFG_BUS_START], end = e[MCFG_BUS_END];

		if (rd16(e + MCFG_SEGMENT) != 0 || end < start || base == 0 ||
		    (base & (((u64)1 << MCFG_BUS_SHIFT) - 1)))
			continue;
		out->base = base;
		out->bus_start = start;
		out->bus_end = end;
		return true;
	}
	return false;
}

const struct acpi_sdt_header *acpi_dsdt(const struct acpi_root *root)
{
	const struct acpi_sdt_header *f = acpi_find(root, "FACP", FADT_LEN_DSDT);

	if (!f)
		return NULL;

	const u8 *t = (const u8 *)f;
	u64 addr = f->length >= FADT_LEN_X_DSDT ? rd64(t + FADT_X_DSDT) : 0;

	if (!addr)
		addr = rd32(t + FADT_DSDT);

	const struct acpi_sdt_header *d = acpi_table_at(addr, root->map);

	return d && same(d->signature, "DSDT", 4) ? d : NULL;
}
