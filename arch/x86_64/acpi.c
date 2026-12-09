/*
 * Project: OS-001
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI table reading (ACPI Specification 6.5, chapter 5): the root pointer (RSDP), the
 * root table (XSDT, or the RSDT on ACPI 1.0), the Multiple APIC Description Table
 * (MADT) and the PCI Express memory mapped configuration table (MCFG, from the PCI
 * Firmware Specification 3.2, 4.1.2), and for power control the Fixed ACPI Description
 * Table (FADT, 5.2.9) and the \_S5 object in the DSDT (7.4.2). The tables come from the firmware,
 * so nothing in them is trusted: each is mapped read-only, and its signature, length and checksum
 * are checked before any field is used; every MADT entry must lie inside the table.
 */

#include "arch/x86_64/acpi.h"
#include "arch.h"
#include "arch/x86_64/io.h"
#include "arch/x86_64/mem.h"
#include "compiler.h"
#include "hal.h"
#include "lib/aml.h"
#include "mmio.h"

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

/* FADT field offsets (5.2.9, Table 5.9) and the table length each needs. */
#define FADT_DSDT	     40
#define FADT_SMI_CMD	     48
#define FADT_ACPI_ENABLE     52
#define FADT_PM1A_CNT	     64
#define FADT_PM1B_CNT	     68
#define FADT_FLAGS	     112
#define FADT_RESET_REG	     116
#define FADT_RESET_VALUE     128
#define FADT_X_DSDT	     140
#define FADT_X_PM1A_CNT	     172
#define FADT_X_PM1B_CNT	     184
#define FADT_SLEEP_CONTROL   244
#define FADT_LEN_MIN	     116u /* through Flags (ACPI 1.0 tables are this long) */
#define FADT_LEN_RESET	     129u
#define FADT_LEN_X_DSDT	     148u
#define FADT_LEN_X_PM1	     196u
#define FADT_LEN_SLEEP	     256u
#define FADT_RESET_REG_SUP   (1u << 10)
#define FADT_HW_REDUCED_ACPI (1u << 20)

/* Generic Address Structure (5.2.3.2): address space, then the address at offset 4. */
#define GAS_SPACE   0
#define GAS_ADDRESS 4
#define IO_PORT_MAX 0xffffu

/* PM1 control register (4.8.3.2.1) and the hardware-reduced sleep control register
 * (4.8.3.7). */
#define PM1_SCI_EN	  (1u << 0)
#define PM1_SLP_TYP_SHIFT 10
#define PM1_SLP_TYP_MASK  (7u << PM1_SLP_TYP_SHIFT)
#define PM1_SLP_EN	  (1u << 13)
#define SLEEP_TYP_SHIFT	  2
#define SLEEP_EN	  (1u << 5)

#define ACPI_ENABLE_POLLS 1000000u
#define POWER_WAIT_MS	  1000u /* how long a switch-off or reset may take to happen */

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

static u64 rd64(const u8 *p)
{
	return rd32(p) | (u64)rd32(p + 4) << 32;
}

/* A Generic Address Structure for the register at gas: its space and address, if the
 * kernel can use it (memory, or an I/O port below 64 KiB, mapped if memory). */
static bool gas_usable(const u8 *gas, u8 *space, u64 *addr)
{
	*space = gas[GAS_SPACE];
	*addr = rd64(gas + GAS_ADDRESS);
	if (*addr == 0)
		return false;
	if (*space == ACPI_SPACE_IO)
		return *addr <= IO_PORT_MAX;
	return *space == ACPI_SPACE_MEMORY && x86_mmu_map_device(*addr & ~(u64)0xfff, 0x1000);
}

/* A PM1 control block: the extended field if it is an I/O port, else the 32-bit one. */
static u16 pm1_port(const struct sdt_header *fadt, u32 legacy, u32 extended)
{
	const u8 *t = (const u8 *)fadt;
	u8 space;
	u64 addr;

	if (fadt->length >= FADT_LEN_X_PM1 && gas_usable(t + extended, &space, &addr) &&
	    space == ACPI_SPACE_IO)
		return (u16)addr;
	u32 port = rd32(t + legacy);

	return port <= IO_PORT_MAX ? (u16)port : 0;
}

static void read_fadt(const struct sdt_header *fadt, struct acpi_info *info)
{
	const u8 *t = (const u8 *)fadt;
	struct acpi_power *pw = &info->power;
	u32 flags = rd32(t + FADT_FLAGS);
	u8 space;
	u64 addr;

	pw->reduced = (flags & FADT_HW_REDUCED_ACPI) != 0;
	if (pw->reduced) {
		if (fadt->length >= FADT_LEN_SLEEP &&
		    gas_usable(t + FADT_SLEEP_CONTROL, &space, &addr)) {
			pw->sleep_control = addr;
			pw->sleep_control_space = space;
		}
	} else {
		pw->pm1a_cnt = pm1_port(fadt, FADT_PM1A_CNT, FADT_X_PM1A_CNT);
		pw->pm1b_cnt = pm1_port(fadt, FADT_PM1B_CNT, FADT_X_PM1B_CNT);
		pw->smi_cmd = rd32(t + FADT_SMI_CMD);
		pw->acpi_enable = t[FADT_ACPI_ENABLE];
	}
	if ((flags & FADT_RESET_REG_SUP) && fadt->length >= FADT_LEN_RESET &&
	    gas_usable(t + FADT_RESET_REG, &space, &addr)) {
		pw->reset_known = true;
		pw->reset_space = space;
		pw->reset_addr = addr;
		pw->reset_value = t[FADT_RESET_VALUE];
	}

	/* The DSDT: the 64-bit address if there is one. */
	u64 dsdt_addr = rd32(t + FADT_DSDT);

	if (fadt->length >= FADT_LEN_X_DSDT && rd64(t + FADT_X_DSDT))
		dsdt_addr = rd64(t + FADT_X_DSDT);
	const struct sdt_header *dsdt = table_at(dsdt_addr);

	if (dsdt && same(dsdt->signature, "DSDT", 4))
		pw->s5_known =
		    aml_find_s5((const u8 *)dsdt + sizeof(*dsdt), dsdt->length - (u32)sizeof(*dsdt),
				&pw->slp_typ_a, &pw->slp_typ_b);
}

static void write8(u8 space, u64 addr, u8 v)
{
	if (space == ACPI_SPACE_IO)
		outb((u16)addr, v);
	else
		mmio_write8((uptr)addr, v);
}

/* Give the machine time to react; returns if it did not. */
static void power_wait(void)
{
	u64 start = hal_counter(), ticks = hal_counter_freq() / 1000 * POWER_WAIT_MS;

	while (hal_counter() - start < ticks)
		__asm__ volatile("pause");
}

void acpi_poweroff(const struct acpi_power *pw)
{
	arch_irq_disable();
	if (!pw->s5_known)
		return;
	if (pw->reduced) {
		if (!pw->sleep_control)
			return;
		write8(pw->sleep_control_space, pw->sleep_control,
		       (u8)(pw->slp_typ_a << SLEEP_TYP_SHIFT | SLEEP_EN));
		power_wait();
		return;
	}
	if (!pw->pm1a_cnt)
		return;
	/* Legacy machines may start outside ACPI mode: ask the firmware to switch (4.8.2.1). */
	if (!(inw(pw->pm1a_cnt) & PM1_SCI_EN) && pw->smi_cmd && pw->smi_cmd <= IO_PORT_MAX &&
	    pw->acpi_enable) {
		outb((u16)pw->smi_cmd, pw->acpi_enable);
		for (u32 i = 0; i < ACPI_ENABLE_POLLS && !(inw(pw->pm1a_cnt) & PM1_SCI_EN); i++)
			__asm__ volatile("pause");
	}
	/* SLP_TYP and SLP_EN together, PM1a then PM1b (7.4.2, 16.1.7). */
	outw(pw->pm1a_cnt, (u16)((inw(pw->pm1a_cnt) & ~PM1_SLP_TYP_MASK) |
				 (u32)pw->slp_typ_a << PM1_SLP_TYP_SHIFT | PM1_SLP_EN));
	if (pw->pm1b_cnt)
		outw(pw->pm1b_cnt, (u16)((inw(pw->pm1b_cnt) & ~PM1_SLP_TYP_MASK) |
					 (u32)pw->slp_typ_b << PM1_SLP_TYP_SHIFT | PM1_SLP_EN));
	power_wait();
}

void acpi_reset(const struct acpi_power *pw)
{
	arch_irq_disable();
	if (!pw->reset_known)
		return;
	write8(pw->reset_space, pw->reset_addr, pw->reset_value);
	power_wait();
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

	bool madt = false, mcfg = false, fadt = false;

	for (u32 i = 0; i < n && !(madt && mcfg && fadt); i++) {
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
		} else if (!fadt && same(t->signature, "FACP", 4) && t->length >= FADT_LEN_MIN) {
			read_fadt(t, info);
			fadt = true;
		}
	}
	if (!madt) {
		*why = "no MADT";
		return false;
	}
	return true;
}
