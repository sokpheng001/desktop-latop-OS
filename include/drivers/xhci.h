/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * xHCI USB host controllers (drivers/xhci/xhci.c): the controller is taken from the
 * firmware, reset and started; the devices on its ports are given an address and their
 * device descriptors read; boot keyboards and mice are configured and polled, and sticks
 * (mass storage) identified and read.
 */

#ifndef OS001_DRIVERS_XHCI_H
#define OS001_DRIVERS_XHCI_H

#include "drivers/pci.h"
#include "drivers/usb_msc.h"
#include "drivers/usb_report.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* USB host controller, xHCI (PCI class 0C.03.30). */
#define PCI_CLASS_SERIAL_BUS 0x0c
#define PCI_SUBCLASS_USB     0x03
#define PCI_PROGIF_XHCI	     0x30

#define XHCI_MAX_PORTS	 255
#define XHCI_MAX_DEVICES 8

/* Port speeds (xHCI 1.2, 7.2.2.1.1: the default Protocol Speed IDs). */
enum xhci_speed {
	XHCI_SPEED_NONE = 0,
	XHCI_SPEED_FULL = 1,  /* 12 Mb/s */
	XHCI_SPEED_LOW = 2,   /* 1.5 Mb/s */
	XHCI_SPEED_HIGH = 3,  /* 480 Mb/s */
	XHCI_SPEED_SUPER = 4, /* 5 Gb/s and up */
};

/* A device on a root port, addressed, with what its device descriptor says (USB 2.0,
 * 9.6.1). */
struct xhci_device {
	u32 port, slot;
	enum xhci_speed speed;
	u8 *in_ctx, *out_ctx; /* pages: input context, the controller's device context */
	u8 *ep0_ring;	      /* page: transfer ring of the default control endpoint */
	u32 ep0_index;
	bool ep0_cycle;
	u16 usb_version, vendor, product;
	u8 device_class, subclass, protocol, max_packet0;
	/* A boot keyboard or mouse (USB HID 1.11), or a tablet (report protocol, its report
	 * layout from its report descriptor): its interrupt IN endpoint, polled for
	 * reports. */
	bool keyboard, mouse, tablet, hid_failed;
	struct usb_tablet tablet_layout;
	u32 hid_dci, hid_len; /* device context index of the endpoint; bytes asked for */
	u8 *hid_ring;	      /* page: the endpoint's transfer ring */
	u8 *hid_buf;	      /* page: where the controller puts each report */
	u32 hid_index;
	bool hid_cycle;
	u64 hid_trb; /* the TRB waiting for the next report */
	u8 hid_state[8];
	/* A stick (USB mass storage, Bulk-Only Transport): its bulk endpoints and what it
	 * said it is. */
	bool storage;
	u32 msc_in_dci, msc_out_dci;
	u8 *msc_in_ring, *msc_out_ring; /* pages: the endpoints' transfer rings */
	u32 msc_in_index, msc_out_index;
	bool msc_in_cycle, msc_out_cycle;
	u32 msc_tag;
	struct usb_msc_inquiry msc_id;
	u64 msc_blocks;
	u32 msc_block_size;
	u8 *msc_buf; /* page: where the stick puts the blocks read, copied out from there */
	bool msc_failed;
	/* the bulk transfer being waited for, and its event's status once it ended */
	bool msc_waiting;
	u64 msc_wait_trb;
	u32 msc_wait_dci, msc_event;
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
	u8 *data; /* page the controller writes device data into; copied out from there */
	struct xhci_device devices[XHCI_MAX_DEVICES];
	u32 device_count;
	bool polling; /* xhci_poll owns the event ring: no more commands */
};

/*
 * Take over the xHCI controller pci: map its registers with map, take it from the
 * firmware, reset it, set up its rings with interrupts off, start it and check that it
 * answers a command. Returns 0, or -1 with a reason in *why.
 */
int xhci_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct xhci *x,
	       const char **why);

/*
 * The same for a controller that is not on PCI (named by ACPI as PNP0D10, as on ARM
 * laptops): its registers at base, size bytes (page-aligned, at most 1 MiB), mapped
 * with map. The caller makes sure the controller can reach memory (DMA); like the PCI
 * path, the driver assumes cache-coherent DMA.
 */
int xhci_probe_mmio(u64 base, u64 size, bool (*map)(u64 addr, u64 size), struct xhci *x,
		    const char **why);

/*
 * Every port with a device: reset the port if needed (USB 2 ports), enable a device slot,
 * address the device and read its device descriptor (checked). Fills x->devices; returns
 * how many were set up. A device that fails is skipped and its slot given back.
 */
u32 xhci_enumerate(struct xhci *x);

/*
 * Boot keyboards and mice among the devices (USB HID 1.11, boot protocol) are configured
 * by xhci_enumerate, which then hands the event ring to xhci_poll and asks each one
 * for its first report; no more commands are run after that.
 *
 * xhci_poll takes every event the controller has posted and turns keyboard reports into
 * key events of the keyboard layer (include/keyboard.h), and mouse reports into pointer
 * movements (include/pointer.h). Never waits; called from the timer tick.
 */
void xhci_poll(struct xhci *x);

/*
 * Read count blocks from block lba of the stick d (msc_block_size bytes each) into buf,
 * with SCSI READ (10) commands. Interrupts are held off during each command. Returns 0,
 * or -1 for a request outside the stick or a failed read; after a transport failure the
 * stick is not used again.
 */
int xhci_msc_read(struct xhci *x, struct xhci_device *d, u64 lba, void *buf, u32 count);

/* Port n (1 to max_ports): the speed of the device connected to it, or NONE. */
enum xhci_speed xhci_port_speed(const struct xhci *x, u32 port);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_XHCI_H */
