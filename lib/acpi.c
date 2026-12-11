/*
 * Project: OS-001
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI table finding and checking (ACPI Specification 6.5, 5.2.5 and 5.2.6). The tables
 * come from the firmware, so nothing in them is trusted: the root pointer's signature,
 * length and checksums, and every table's length and checksum, are checked before any
 * other field is used, and no read goes past a checked length.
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
