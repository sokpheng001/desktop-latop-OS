/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * PCI device discovery through the PCI Express memory-mapped configuration space (PCI
 * Express Base Specification 4.0, 7.2.2: function f of device d on bus b has 4 KiB at
 * base + (b << 20 | d << 15 | f << 12)). Register layout from the PCI Local Bus
 * Specification 3.0, 6.1, and the PCI-to-PCI Bridge Architecture Specification 1.2, 3.2.
 *
 * Everything read from configuration space is device data, so it is checked: a bridge
 * may only lead to a higher bus inside the firmware's range, each bus is scanned at most
 * once, and every loop is bounded by the fixed numbers of buses, devices and functions.
 */

#include "drivers/pci.h"
#include "mmio.h"

#define PCI_DEVICES	32
#define PCI_FUNCTIONS	8
#define PCI_BUSES	256
#define PCI_BUS_SHIFT	20
#define PCI_DEV_SHIFT	15
#define PCI_FN_SHIFT	12
#define PCI_BUS_SIZE	(1ul << PCI_BUS_SHIFT)
#define PCI_CONFIG_SIZE 4096u

/* Type 0 and type 1 header registers. */
#define PCI_ID		  0x00 /* vendor [15:0], device [31:16] */
#define PCI_CLASS	  0x08 /* revision [7:0], prog IF [15:8], subclass [23:16], class [31:24] */
#define PCI_HEADER	  0x0c /* header type in [23:16] */
#define PCI_BRIDGE_BUSES  0x18 /* primary [7:0], secondary [15:8], subordinate [23:16] */
#define PCI_HEADER_MULTI  0x80u
#define PCI_HEADER_TYPE	  0x7fu
#define PCI_HEADER_BRIDGE 0x01u
#define PCI_VENDOR_NONE	  0xffffu

static uptr config_addr(const struct pci_ecam *ecam, u32 bus, u32 dev, u32 fn)
{
	return (uptr)(ecam->base + ((u64)bus << PCI_BUS_SHIFT | (u64)dev << PCI_DEV_SHIFT |
				    (u64)fn << PCI_FN_SHIFT));
}

u32 pci_read32(const struct pci_dev *d, u32 offset)
{
	if (offset >= PCI_CONFIG_SIZE || (offset & 3))
		return 0xffffffffu;
	return mmio_read32(d->config + offset);
}

void pci_write32(const struct pci_dev *d, u32 offset, u32 value)
{
	if (offset < PCI_CONFIG_SIZE && !(offset & 3))
		mmio_write32(d->config + offset, value);
}

const char *pci_class_name(const struct pci_dev *d)
{
	switch (d->class_code) {
	case PCI_CLASS_STORAGE:
		if (d->subclass == PCI_SUBCLASS_SATA && d->prog_if == PCI_PROGIF_AHCI)
			return "SATA (AHCI)";
		if (d->subclass == PCI_SUBCLASS_NVME)
			return "NVMe";
		return "storage";
	case 0x02:
		return "network";
	case 0x03:
		return "display";
	case 0x04:
		return "multimedia";
	case PCI_CLASS_BRIDGE:
		switch (d->subclass) {
		case 0x00:
			return "host bridge";
		case 0x01:
			return "ISA bridge";
		case PCI_SUBCLASS_PCI_PCI:
			return "PCI bridge";
		default:
			return "bridge";
		}
	case 0x0c:
		return d->subclass == 0x03 ? "USB" : d->subclass == 0x05 ? "SMBus" : "serial bus";
	default:
		return "other";
	}
}

struct scan {
	const struct pci_ecam *ecam;
	struct pci_dev *out;
	int max, found;
	bool seen[PCI_BUSES];
	/* Buses waiting to be scanned (a bus is queued at most once, so 256 is enough). */
	u8 queue[PCI_BUSES];
	u32 head, tail;
};

static void queue_bus(struct scan *s, u32 bus)
{
	if (bus < s->ecam->bus_start || bus > s->ecam->bus_end || s->seen[bus])
		return;
	s->seen[bus] = true;
	s->queue[s->tail++] = (u8)bus;
}

static void add_function(struct scan *s, u32 bus, u32 dev, u32 fn, uptr cfg)
{
	u32 cls = mmio_read32(cfg + PCI_CLASS);
	u32 id = mmio_read32(cfg + PCI_ID);
	u32 type = (mmio_read32(cfg + PCI_HEADER) >> 16) & PCI_HEADER_TYPE;

	if (s->found < s->max) {
		struct pci_dev *d = &s->out[s->found];

		d->bus = (u8)bus;
		d->dev = (u8)dev;
		d->func = (u8)fn;
		d->vendor = (u16)id;
		d->device = (u16)(id >> 16);
		d->prog_if = (u8)(cls >> 8);
		d->subclass = (u8)(cls >> 16);
		d->class_code = (u8)(cls >> 24);
		d->config = cfg;
	}
	s->found++;
	/* A bridge leads to its secondary bus, which must lie after this one. */
	if (type == PCI_HEADER_BRIDGE) {
		u32 secondary = (mmio_read32(cfg + PCI_BRIDGE_BUSES) >> 8) & 0xffu;

		if (secondary > bus)
			queue_bus(s, secondary);
	}
}

int pci_scan(const struct pci_ecam *ecam, struct pci_dev *out, int max)
{
	static struct scan s;

	s = (struct scan){.ecam = ecam, .out = out, .max = max};
	if (ecam->bus_end < ecam->bus_start)
		return 0;
	queue_bus(&s, ecam->bus_start);
	while (s.head < s.tail) {
		u32 bus = s.queue[s.head++];

		if (!ecam->map(ecam->base + ((u64)bus << PCI_BUS_SHIFT), PCI_BUS_SIZE))
			return -1;
		for (u32 dev = 0; dev < PCI_DEVICES; dev++) {
			uptr cfg = config_addr(ecam, bus, dev, 0);

			if ((mmio_read32(cfg + PCI_ID) & 0xffffu) == PCI_VENDOR_NONE)
				continue;
			bool multi = (mmio_read32(cfg + PCI_HEADER) >> 16) & PCI_HEADER_MULTI;

			for (u32 fn = 0; fn < (multi ? PCI_FUNCTIONS : 1u); fn++) {
				uptr f = config_addr(ecam, bus, dev, fn);

				if ((mmio_read32(f + PCI_ID) & 0xffffu) != PCI_VENDOR_NONE)
					add_function(&s, bus, dev, fn, f);
			}
		}
	}
	return s.found < max ? s.found : max;
}

/*
 * Bus numbers and memory windows when no firmware has set them up (PCI-to-PCI Bridge
 * Architecture Specification 1.2, 3.2.5; PCI Local Bus Specification 3.0, 6.2.5.1).
 * Depth first: each bridge gets the next bus number, its subordinate bus is set once the
 * buses behind it are numbered, and its memory window covers what was placed behind it.
 * Every memory BAR is placed, naturally aligned, inside the host bridge's 32-bit memory
 * window. I/O BARs and prefetchable bridge windows are left off. Endpoints keep memory
 * decoding and bus mastering off: the driver that takes a device turns them on.
 */
#define PCI_COMMAND		0x04
#define PCI_COMMAND_IO		(1u << 0)
#define PCI_COMMAND_MEMORY	(1u << 1)
#define PCI_COMMAND_BUS_MASTER	(1u << 2)
#define PCI_BAR0		0x10
#define PCI_BARS_TYPE0		6u
#define PCI_BARS_TYPE1		2u
#define PCI_BAR_IO		1u
#define PCI_BAR_TYPE_MASK	0x6u
#define PCI_BAR_TYPE_64		0x4u
#define PCI_BAR_FLAGS		0xfu
#define PCI_BRIDGE_IO		0x1c /* I/O base [7:0], limit [15:8] */
#define PCI_BRIDGE_MEM		0x20 /* base [15:4] = address [31:20]; limit in [31:20] */
#define PCI_BRIDGE_PREF		0x24
#define PCI_BRIDGE_PREF_BASE_HI 0x28
#define PCI_BRIDGE_PREF_LIM_HI	0x2c
#define PCI_BRIDGE_WINDOW_ALIGN (1ul << 20) /* bridge memory windows are 1 MiB grained */
#define PCI_BRIDGE_IO_OFF	0x00f0u	    /* base above limit: no I/O forwarded */
#define PCI_BRIDGE_MEM_OFF	0x0000fff0u /* base above limit: no memory forwarded */
#define PCI_MAX_DEPTH		8	    /* bridges behind bridges */

struct assign {
	const struct pci_ecam *ecam;
	u64 next, end;	 /* free part of the memory window */
	u32 last_bus;	 /* highest bus number given out */
	const char *why; /* set on failure */
};

static u64 align_up(u64 v, u64 a)
{
	return (v + a - 1) & ~(a - 1);
}

/* Size and place the memory BARs of the function at cfg (nbars of them). */
static bool assign_bars(struct assign *a, uptr cfg, u32 nbars)
{
	for (u32 i = 0; i < nbars; i++) {
		uptr reg = cfg + PCI_BAR0 + 4 * i;
		u32 orig = mmio_read32(reg);
		bool bar64 = (orig & PCI_BAR_TYPE_MASK) == PCI_BAR_TYPE_64;

		if (orig & PCI_BAR_IO)
			continue;
		if (bar64 && i + 1 >= nbars) {
			a->why = "64-bit BAR in the last slot";
			return false;
		}
		mmio_write32(reg, 0xffffffffu);
		u32 lo = mmio_read32(reg) & ~PCI_BAR_FLAGS;
		u32 hi = 0xffffffffu;

		if (bar64) {
			mmio_write32(reg + 4, 0xffffffffu);
			hi = mmio_read32(reg + 4);
		}
		u64 mask = (u64)hi << 32 | lo;

		if (lo == 0 && (!bar64 || hi == 0)) { /* not implemented */
			mmio_write32(reg, 0);
			if (bar64)
				mmio_write32(reg + 4, 0);
			i += bar64;
			continue;
		}
		u64 size = ~mask + 1;
		u64 base = align_up(a->next, size);

		if (size == 0 || (size & (size - 1)) || base < a->next || base > a->end ||
		    a->end - base < size) {
			a->why = "the memory window is too small for the devices";
			return false;
		}
		mmio_write32(reg, (u32)base);
		if (bar64)
			mmio_write32(reg + 4, (u32)(base >> 32));
		a->next = base + size;
		i += bar64;
	}
	return true;
}

static bool assign_bus(struct assign *a, u32 bus, int depth);

/* Number the buses behind the bridge at cfg (on bus) and open its memory window. */
static bool assign_bridge(struct assign *a, u32 bus, uptr cfg, int depth)
{
	u32 buses = mmio_read32(cfg + PCI_BRIDGE_BUSES);
	u32 cmd = mmio_read32(cfg + PCI_COMMAND) & 0xffffu;

	mmio_write32(cfg + PCI_COMMAND, cmd & ~(PCI_COMMAND_IO | PCI_COMMAND_MEMORY));
	if (!assign_bars(a, cfg, PCI_BARS_TYPE1))
		return false;
	mmio_write32(cfg + PCI_BRIDGE_IO, PCI_BRIDGE_IO_OFF);
	mmio_write32(cfg + PCI_BRIDGE_PREF, PCI_BRIDGE_MEM_OFF);
	mmio_write32(cfg + PCI_BRIDGE_PREF_BASE_HI, 0);
	mmio_write32(cfg + PCI_BRIDGE_PREF_LIM_HI, 0);
	if (a->last_bus >= a->ecam->bus_end || depth >= PCI_MAX_DEPTH) {
		/* No bus number left (or too deep): nothing behind it is reachable. */
		mmio_write32(cfg + PCI_BRIDGE_BUSES, buses & 0xff000000u);
		mmio_write32(cfg + PCI_BRIDGE_MEM, PCI_BRIDGE_MEM_OFF);
		return true;
	}
	u32 secondary = ++a->last_bus;

	/* Subordinate at the top for now, so the scan below reaches every bus behind. */
	mmio_write32(cfg + PCI_BRIDGE_BUSES,
		     (buses & 0xff000000u) | a->ecam->bus_end << 16 | secondary << 8 | bus);
	a->next = align_up(a->next, PCI_BRIDGE_WINDOW_ALIGN);

	u64 start = a->next;

	if (!assign_bus(a, secondary, depth + 1))
		return false;
	mmio_write32(cfg + PCI_BRIDGE_BUSES,
		     (buses & 0xff000000u) | a->last_bus << 16 | secondary << 8 | bus);
	a->next = align_up(a->next, PCI_BRIDGE_WINDOW_ALIGN);
	if (a->next > a->end + 1) {
		a->why = "the memory window is too small for the bridges";
		return false;
	}
	if (a->next > start)
		mmio_write32(cfg + PCI_BRIDGE_MEM,
			     (u32)((a->next - 1) & 0xfff00000u) | (u32)((start >> 16) & 0xfff0u));
	else
		mmio_write32(cfg + PCI_BRIDGE_MEM, PCI_BRIDGE_MEM_OFF);
	mmio_write32(cfg + PCI_COMMAND, cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER);
	return true;
}

static bool assign_bus(struct assign *a, u32 bus, int depth)
{
	const struct pci_ecam *ecam = a->ecam;

	if (!ecam->map(ecam->base + ((u64)bus << PCI_BUS_SHIFT), PCI_BUS_SIZE)) {
		a->why = "cannot map the configuration space";
		return false;
	}
	for (u32 dev = 0; dev < PCI_DEVICES; dev++) {
		uptr cfg0 = config_addr(ecam, bus, dev, 0);

		if ((mmio_read32(cfg0 + PCI_ID) & 0xffffu) == PCI_VENDOR_NONE)
			continue;
		bool multi = (mmio_read32(cfg0 + PCI_HEADER) >> 16) & PCI_HEADER_MULTI;

		for (u32 fn = 0; fn < (multi ? PCI_FUNCTIONS : 1u); fn++) {
			uptr cfg = config_addr(ecam, bus, dev, fn);

			if ((mmio_read32(cfg + PCI_ID) & 0xffffu) == PCI_VENDOR_NONE)
				continue;
			u32 type = (mmio_read32(cfg + PCI_HEADER) >> 16) & PCI_HEADER_TYPE;

			if (type == PCI_HEADER_BRIDGE) {
				if (!assign_bridge(a, bus, cfg, depth))
					return false;
			} else if (type == 0) {
				u32 cmd = mmio_read32(cfg + PCI_COMMAND) & 0xffffu;

				mmio_write32(cfg + PCI_COMMAND,
					     cmd & ~(PCI_COMMAND_IO | PCI_COMMAND_MEMORY |
						     PCI_COMMAND_BUS_MASTER));
				if (!assign_bars(a, cfg, PCI_BARS_TYPE0))
					return false;
			}
		}
	}
	return true;
}

int pci_assign(const struct pci_ecam *ecam, u64 mem_base, u64 mem_size, const char **why)
{
	static struct assign a;

	*why = "";
	if (ecam->bus_end < ecam->bus_start || mem_size == 0 || mem_base + mem_size < mem_base ||
	    mem_base + mem_size > (1ull << 32)) {
		*why = "no usable 32-bit memory window";
		return -1;
	}
	a = (struct assign){.ecam = ecam,
			    .next = mem_base,
			    .end = mem_base + mem_size - 1,
			    .last_bus = ecam->bus_start};
	if (!assign_bus(&a, ecam->bus_start, 0)) {
		*why = a.why;
		return -1;
	}
	return (int)(a.last_bus - ecam->bus_start);
}
