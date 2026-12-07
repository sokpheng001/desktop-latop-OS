/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * xHCI USB host controllers (drivers/xhci/xhci.c): the controller is taken from the
 * firmware, reset and started, and its ports are read. Talking to the devices on them
 * follows in later steps.
 */

#ifndef OS001_DRIVERS_XHCI_H
#define OS001_DRIVERS_XHCI_H

#include "drivers/pci.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* USB host controller, xHCI (PCI class 0C.03.30). */
#define PCI_CLASS_SERIAL_BUS 0x0c
#define PCI_SUBCLASS_USB     0x03
#define PCI_PROGIF_XHCI	     0x30

#define XHCI_MAX_PORTS 255

/* Port speeds (xHCI 1.2, 7.2.2.1.1: the default Protocol Speed IDs). */
enum xhci_speed {
	XHCI_SPEED_NONE = 0,
	XHCI_SPEED_FULL = 1,  /* 12 Mb/s */
	XHCI_SPEED_LOW = 2,   /* 1.5 Mb/s */
	XHCI_SPEED_HIGH = 3,  /* 480 Mb/s */
	XHCI_SPEED_SUPER = 4, /* 5 Gb/s and up */
};

struct xhci {
	uptr cap, op, rt, db; /* capability, operational, runtime and doorbell registers */
	u32 max_slots, max_ports, version;
	bool ctx64;	/* 64-byte device contexts */
	u8 *dcbaa;	/* page: device context pointers, then the event ring table */
	u8 *cmd_ring;	/* page: command ring */
	u8 *event_ring; /* page: event ring (one segment) */
	u64 *scratch;	/* page: scratchpad buffer pointers, if the controller wants any */
	u32 scratch_count;
	u32 cmd_index, event_index;
	bool cmd_cycle, event_cycle;
	bool failed;
};

/*
 * Take over the xHCI controller pci: map its registers with map, take it from the
 * firmware, reset it, set up its rings with interrupts off, start it and check that it
 * answers a command. Returns 0, or -1 with a reason in *why.
 */
int xhci_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct xhci *x,
	       const char **why);

/* Port n (1 to max_ports): the speed of the device connected to it, or NONE. */
enum xhci_speed xhci_port_speed(const struct xhci *x, u32 port);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_XHCI_H */
