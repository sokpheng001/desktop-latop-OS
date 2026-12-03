/*
 * Project: OS-001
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
