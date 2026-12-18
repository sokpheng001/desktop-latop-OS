/*
 * Project: Wyrm OS
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * Host tests for lib/acpi.c: good ACPI 1.0 and 2.0 tables are found; a bad signature,
 * checksum or length anywhere is refused, and a table that is refused is never used.
 * The SPCR's serial port, the MADT's GIC and the GTDT's timers are read as QEMU's virt
 * machine has them, and broken MADT structures end the walk.
 */

/* Before the C library: types.h defines NULL as the kernel does. */
#include "lib/acpi.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond, what)                                                                          \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			printf("acpi_test: FAILED: %s\n", what);                                   \
			failures++;                                                                \
		}                                                                                  \
	} while (0)

static unsigned char rsdp[36] __attribute__((aligned(16)));
static unsigned char root[64] __attribute__((aligned(16)));
static unsigned char apic[64] __attribute__((aligned(16)));
static unsigned char spcr[80] __attribute__((aligned(16)));

static void put32(unsigned char *p, unsigned long v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static void put64(unsigned char *p, unsigned long long v)
{
	for (int i = 0; i < 8; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static unsigned char fix(const unsigned char *p, unsigned len)
{
	unsigned char s = 0;

	for (unsigned i = 0; i < len; i++)
		s = (unsigned char)(s + p[i]);
	return (unsigned char)-s;
}

static void table(unsigned char *t, const char *sig, unsigned len)
{
	memset(t, 0, len);
	memcpy(t, sig, 4);
	put32(t + 4, len);
	t[8] = 1;
	memcpy(t + 10, "WYRMOS", 6);
	t[9] = fix(t, len);
}

/* ACPI 2.0 (revision 2, XSDT) when xsdt, else 1.0 (revision 0, RSDT). */
static void build(int xsdt)
{
	table(apic, "APIC", 44);
	table(spcr, "SPCR", 80);
	memset(root, 0, sizeof(root));
	if (xsdt) {
		memcpy(root, "XSDT", 4);
		put32(root + 4, 36 + 16);
		put64(root + 36, (unsigned long long)(uptr)apic);
		put64(root + 44, (unsigned long long)(uptr)spcr);
		root[9] = fix(root, 52);
	}

	memset(rsdp, 0, sizeof(rsdp));
	memcpy(rsdp, "RSD PTR ", 8);
	memcpy(rsdp + 9, "WYRMO\x01", 6);
	rsdp[15] = xsdt ? 2 : 0;
	if (xsdt) {
		put32(rsdp + 20, 36);
		put64(rsdp + 24, (unsigned long long)(uptr)root);
	}
	rsdp[8] = fix(rsdp, 20);
	if (xsdt)
		rsdp[32] = fix(rsdp, 36);
}

static int refused_map_calls;

static bool refuse_map(u64 addr, u64 len)
{
	(void)addr;
	(void)len;
	refused_map_calls++;
	return false;
}

/* Lets the root pointer be read; records and refuses anything else. */
static u64 asked;

static bool rsdt_map(u64 addr, u64 len)
{
	(void)len;
	if (addr == (u64)(uptr)rsdp)
		return true;
	asked = addr;
	return false;
}

static bool init(const char *want_why)
{
	struct acpi_root r;
	const char *why = "";
	bool ok = acpi_root_init((u64)(uptr)rsdp, NULL, &r, &why);

	if (!ok && want_why && strcmp(why, want_why) != 0) {
		printf("FAIL: reason \"%s\", expected \"%s\"\n", why, want_why);
		failures++;
	}
	return ok;
}

int main(void)
{
	struct acpi_root r;
	const char *why = "";

	/* Good ACPI 2.0 tables. */
	build(1);
	CHECK(acpi_root_init((u64)(uptr)rsdp, NULL, &r, &why), "good XSDT accepted");
	CHECK(r.revision == 2 && r.xsdt && r.count == 2, "XSDT: revision 2, 2 entries");
	CHECK(strcmp(r.oem_id, "WYRMO?") == 0, "OEM ID printable");
	CHECK(acpi_find(&r, "APIC", 44) == (const void *)apic, "APIC found");
	CHECK(acpi_find(&r, "SPCR", 80) == (const void *)spcr, "SPCR found");
	CHECK(acpi_find(&r, "SPCR", 81) == NULL, "too short a table not found");
	CHECK(acpi_find(&r, "GTDT", 0) == NULL, "missing table not found");
	CHECK(acpi_table(&r, 2) == NULL, "entry past the end refused");

	/* A table whose checksum is off is never returned. */
	spcr[40] ^= 1;
	CHECK(acpi_find(&r, "SPCR", 0) == NULL, "bad table checksum refused");
	build(1);
	put32(spcr + 4, 35); /* shorter than its header */
	spcr[9] = 0;
	spcr[9] = fix(spcr, 35);
	CHECK(acpi_find(&r, "SPCR", 0) == NULL, "table shorter than its header refused");
	build(1);
	put32(apic + 4, ACPI_TABLE_MAX_LENGTH + 1);
	CHECK(acpi_find(&r, "APIC", 0) == NULL, "table longer than the limit refused");
	CHECK(acpi_table_at(0, NULL) == NULL, "address 0 refused");
	CHECK(acpi_table_at(~0ull - 8, NULL) == NULL, "address range that wraps refused");

	/* Bad root pointers and root tables. */
	build(1);
	rsdp[0] = 'X';
	CHECK(!init("bad root pointer"), "bad root pointer signature refused");
	build(1);
	rsdp[8] ^= 1;
	CHECK(!init("bad root pointer"), "bad root pointer checksum refused");
	build(1);
	rsdp[32] ^= 1;
	CHECK(!init("bad extended root pointer"), "bad extended checksum refused");
	build(1);
	put32(rsdp + 20, 35);
	rsdp[8] = 0;
	rsdp[8] = fix(rsdp, 20);
	rsdp[32] = 0;
	rsdp[32] = fix(rsdp, 36);
	CHECK(!init("bad extended root pointer"), "extended length below 36 refused");
	build(1);
	root[40] ^= 1;
	CHECK(!init("bad root table"), "bad XSDT checksum refused");
	build(1);
	memcpy(root, "RSDT", 4);
	root[9] = 0;
	root[9] = fix(root, 52);
	CHECK(!init("bad root table"), "XSDT named RSDT refused");
	CHECK(!acpi_root_init(0, NULL, &r, &why) && strcmp(why, "no root pointer") == 0,
	      "no root pointer");
	CHECK(!acpi_root_init((u64)(uptr)rsdp, refuse_map, &r, &why) && refused_map_calls == 1,
	      "memory the map function refuses is not read");

	/*
	 * ACPI 1.0: the RSDT, at the 32-bit address in the root pointer. Host memory lies
	 * above 4 GiB, so the map function only records which address is asked for.
	 */
	build(0);
	put32(rsdp + 16, 0x12345000);
	rsdp[8] = 0;
	rsdp[8] = fix(rsdp, 20);
	asked = 0;
	CHECK(!acpi_root_init((u64)(uptr)rsdp, rsdt_map, &r, &why) &&
		  strcmp(why, "bad root table") == 0 && asked == 0x12345000,
	      "ACPI 1.0: the RSDT is read from its 32-bit address");

	/* SPCR: a PL011 at 0x09000000, GIC interrupt 33 (as QEMU virt). */
	{
		unsigned char t[80] = {0};
		struct acpi_spcr sp;

		memcpy(t, "SPCR", 4);
		put32(t + 4, 80);
		t[36] = 0x03;
		t[40] = 0; /* memory space */
		put64(t + 44, 0x09000000ull);
		t[52] = 1u << 3;
		put32(t + 54, 33);
		CHECK(acpi_spcr((const void *)t, &sp) && sp.interface_type == ACPI_SPCR_PL011 &&
			  sp.space == ACPI_SPACE_MEMORY && sp.base == 0x09000000ull &&
			  sp.has_gsiv && sp.gsiv == 33,
		      "SPCR: PL011 at 0x09000000, GSI 33");
		t[52] = 1; /* an 8259 interrupt only: no GIC number */
		CHECK(acpi_spcr((const void *)t, &sp) && !sp.has_gsiv && sp.gsiv == 0,
		      "SPCR: no GIC interrupt");
		put32(t + 4, 79);
		CHECK(!acpi_spcr((const void *)t, &sp), "SPCR shorter than 80 bytes refused");
	}

	/* MADT: two CPU interfaces (one disabled), a distributor (GICv2), as QEMU virt. */
	{
		unsigned char t[44 + 80 + 80 + 24 + 16] = {0};
		unsigned char *e = t + 44;
		struct acpi_gic g;
		unsigned len;

		memcpy(t, "APIC", 4);
		e[0] = 0x0b; /* GICC, disabled */
		e[1] = 80;
		put64(e + 32, 0xdead0000ull);
		e += 80;
		e[0] = 0x0b; /* GICC, enabled */
		e[1] = 80;
		put32(e + 12, 1);
		put64(e + 32, 0x08010000ull);
		e += 80;
		e[0] = 0x0c; /* GICD */
		e[1] = 24;
		put64(e + 8, 0x08000000ull);
		e[20] = 2;
		e += 24;
		len = (unsigned)(e - t);
		put32(t + 4, len);
		CHECK(acpi_madt_gic((const void *)t, &g) && g.version == 2 &&
			  g.dist_base == 0x08000000ull && g.cpu_base == 0x08010000ull &&
			  g.cpus == 1 && g.redist_base == 0,
		      "MADT: GICv2, distributor, first enabled CPU interface, 1 CPU");

		/* A GICv3 redistributor range. */
		e[0] = 0x0e;
		e[1] = 16;
		put64(e + 4, 0x080a0000ull);
		put32(t + 4, len + 16);
		CHECK(acpi_madt_gic((const void *)t, &g) && g.redist_base == 0x080a0000ull,
		      "MADT: GICR range read");

		/* A structure running past the end of the table ends the walk. */
		put32(t + 4, len - 1);
		CHECK(!acpi_madt_gic((const void *)t, &g) && g.dist_base == 0,
		      "MADT: structure past the end not read");
		/* A zero length ends the walk instead of looping. */
		put32(t + 4, len);
		t[44 + 80 + 1] = 0;
		CHECK(!acpi_madt_gic((const void *)t, &g) && g.cpus == 0,
		      "MADT: zero-length structure ends the walk");
		t[44 + 80 + 1] = 80;
		put32(t + 4, 43);
		CHECK(!acpi_madt_gic((const void *)t, &g), "MADT shorter than 44 bytes refused");
	}

	/* GTDT: QEMU virt's timers (non-secure EL1 30, virtual 27, level, active high). */
	{
		unsigned char t[104] = {0};
		struct acpi_gtdt g;

		memcpy(t, "GTDT", 4);
		put32(t + 4, 104);
		put32(t + 48, 29); /* secure EL1 timer */
		put32(t + 56, 30);
		put32(t + 60, 0);
		put32(t + 64, 27);
		put32(t + 72, 26); /* EL2 timer */
		CHECK(acpi_gtdt((const void *)t, &g) && g.el1_ns_gsiv == 30 &&
			  g.el1_ns_flags == 0 && g.virt_gsiv == 27,
		      "GTDT: non-secure EL1 timer 30, virtual timer 27");
		put32(t + 60, ACPI_GTDT_EDGE | ACPI_GTDT_ACTIVE_LOW);
		CHECK(acpi_gtdt((const void *)t, &g) && g.el1_ns_flags == 3, "GTDT: timer flags");
		put32(t + 4, 79);
		CHECK(!acpi_gtdt((const void *)t, &g), "GTDT shorter than 80 bytes refused");
	}

	/* MCFG: QEMU virt's high configuration space, buses 0-255, after a bad entry. */
	{
		unsigned char t[44 + 3 * 16] = {0};
		struct acpi_mcfg m;

		memcpy(t, "MCFG", 4);
		put32(t + 4, sizeof(t));
		put64(t + 44, 0x4010080000ull); /* not 1 MiB aligned: skipped */
		t[44 + 11] = 0xff;
		put64(t + 60, 0x30000000ull); /* segment 1: skipped */
		t[60 + 8] = 1;
		t[60 + 11] = 0xff;
		put64(t + 76, 0x4010000000ull);
		t[76 + 11] = 0xff;
		CHECK(acpi_mcfg((const void *)t, &m) && m.base == 0x4010000000ull &&
			  m.bus_start == 0 && m.bus_end == 255,
		      "MCFG: segment 0 at 0x4010000000, buses 0-255");
		t[76 + 10] = 0x10;
		t[76 + 11] = 0x0f;
		CHECK(!acpi_mcfg((const void *)t, &m) && m.base == 0,
		      "MCFG: end bus below start bus refused");
		t[76 + 10] = 0;
		t[76 + 11] = 0xff;
		put32(t + 4, sizeof(t) - 1);
		CHECK(!acpi_mcfg((const void *)t, &m), "MCFG: entry past the table's end not read");
		put32(t + 4, sizeof(t));
		put64(t + 76, 0);
		CHECK(!acpi_mcfg((const void *)t, &m), "MCFG: zero base refused");
	}

	/* SSDTs: every good one in order, a bad checksum and other tables skipped. */
	static unsigned char ssdt1[40] __attribute__((aligned(16)));
	static unsigned char ssdt2[40] __attribute__((aligned(16)));
	static unsigned char ssdt_bad[40] __attribute__((aligned(16)));
	static unsigned char root2[36 + 40] __attribute__((aligned(16)));

	table(ssdt1, "SSDT", 40);
	table(ssdt2, "SSDT", 40);
	table(ssdt_bad, "SSDT", 40);
	ssdt_bad[39] ^= 1; /* its checksum no longer holds */
	memset(root2, 0, sizeof(root2));
	memcpy(root2, "XSDT", 4);
	put32(root2 + 4, sizeof(root2));
	put64(root2 + 36, (unsigned long long)(uptr)apic);
	put64(root2 + 44, (unsigned long long)(uptr)ssdt1);
	put64(root2 + 52, (unsigned long long)(uptr)ssdt_bad);
	put64(root2 + 60, (unsigned long long)(uptr)spcr);
	put64(root2 + 68, (unsigned long long)(uptr)ssdt2);
	root2[9] = fix(root2, sizeof(root2));
	build(1);
	put64(rsdp + 24, (unsigned long long)(uptr)root2);
	rsdp[32] = 0;
	rsdp[32] = fix(rsdp, 36);
	CHECK(acpi_root_init((u64)(uptr)rsdp, NULL, &r, &why) && r.count == 5,
	      "XSDT with SSDTs: 5 entries");

	u32 at = 0;
	const struct acpi_sdt_header *s1 = acpi_next_ssdt(&r, &at);

	CHECK(s1 == (const void *)ssdt1 && at == 2, "first SSDT");

	const struct acpi_sdt_header *s2 = acpi_next_ssdt(&r, &at);

	CHECK(s2 == (const void *)ssdt2 && at == 5, "second SSDT, the bad one skipped");
	CHECK(acpi_next_ssdt(&r, &at) == NULL && at == 5, "no more SSDTs");
	build(1);
	CHECK(acpi_root_init((u64)(uptr)rsdp, NULL, &r, &why), "XSDT without SSDTs");
	at = 0;
	CHECK(acpi_next_ssdt(&r, &at) == NULL, "none found where there are none");

	if (failures) {
		printf("acpi_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("  PASS    acpi: root pointer, root tables, table checks, SPCR, MADT GIC, GTDT, MCFG, "
	     "SSDTs");
	return 0;
}
