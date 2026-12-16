/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * virtio devices over PCI (drivers/virtio_pci/virtio_pci.c): the modern transport of
 * OASIS "Virtual I/O Device (VIRTIO) Version 1.2", section 4.1, as on QEMU/KVM, Proxmox
 * and similar hosts: block devices (requests through virtio_blk_rw), keyboards,
 * entropy devices (random data) and consoles.
 */

#ifndef OS001_DRIVERS_VIRTIO_PCI_H
#define OS001_DRIVERS_VIRTIO_PCI_H

#include "drivers/pci.h"
#include "drivers/virtio.h"
#include "types.h"

#ifndef __ASSEMBLY__

#define PCI_VENDOR_VIRTIO 0x1af4u

/* Whether pci is a virtio block device: modern (0x1042) or transitional (0x1001). */
bool virtio_pci_is_blk(const struct pci_dev *pci);

/*
 * Set up the virtio block device pci through its modern interface: its virtio
 * capabilities found and checked against its BARs (mapped with map), the device reset,
 * VERSION_1 negotiated, its request queue set up and its capacity read. Fills *blk for
 * virtio_blk_rw. Returns 0, or -1 with a reason in *why.
 */
int virtio_pci_blk_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			 struct virtio_blk *blk, const char **why);

/* Whether pci is a virtio input device (0x1052; there is no transitional one). */
bool virtio_pci_is_input(const struct pci_dev *pci);

/*
 * Set up the virtio input device pci if it is a keyboard, like virtio_pci_blk_probe:
 * its event queue filled with buffers. The device's interrupts stay off; the caller
 * calls virtio_input_poll (drivers/virtio.h) from the timer tick. Returns 0, or -1 with
 * a reason in *why ("not a keyboard" for other input devices, which are reset).
 */
int virtio_pci_input_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			   struct virtio_input *in, const char **why);

/* Most random bytes one virtio_pci_rng_read call returns. */
#define VIRTIO_RNG_MAX 1024u

/* Whether pci is a virtio entropy device: modern (0x1044) or transitional (0x1005). */
bool virtio_pci_is_rng(const struct pci_dev *pci);

/*
 * Ask the virtio entropy device pci (5.4) once for len bytes (1 to VIRTIO_RNG_MAX) of
 * random data: one device-writable buffer on its request queue, polled with a time
 * limit. The device is then reset, so it no longer reaches the buffer, which is wiped
 * and freed. Returns the number of bytes the device wrote to out (at most len), or -1
 * with a reason in *why. In a virtual machine the data comes from the host, which the
 * guest has to trust anyway.
 */
int virtio_pci_rng_read(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), u8 *out,
			u32 len, const char **why);

/* Bytes a virtio console collects before it sends them (a line usually fits). */
#define VIRTIO_CONSOLE_TX_MAX 1024u

/* A virtio console (5.3): port 0 only, polled. */
struct virtio_console {
	uptr rx, tx;		   /* one page each: the receive and transmit queues */
	uptr rx_notify, tx_notify; /* their notify addresses */
	u16 rx_avail, rx_used;	   /* receive buffers handed over, and taken back (wrap) */
	u16 tx_avail;		   /* transmit buffers handed over (wraps) */
	u32 rx_pos;		   /* bytes already taken from the current receive buffer */
	u32 tx_len;		   /* bytes waiting in the transmit buffer */
	bool ready;		   /* set up and answering */
	bool busy;		   /* inside a send: a nested write is dropped */
};

/* Whether pci is a virtio console: modern (0x1043) or transitional (0x1003). */
bool virtio_pci_is_console(const struct pci_dev *pci);

/*
 * Set up the virtio console pci (5.3) without any feature (one port, no control queue):
 * its receive queue is filled with buffers the device writes typed bytes into, and its
 * transmit queue sends what virtio_console_putc collects. Apple's Virtualization
 * framework gives a virtual machine its serial port this way. Returns 0, or -1 with a
 * reason in *why.
 */
int virtio_pci_console_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			     struct virtio_console *con, const char **why);

/* Collect c for the console; a full buffer or a newline sends what was collected. */
void virtio_console_putc(struct virtio_console *con, char c);

/* Send what was collected, waiting (with a time limit) until the device has it. */
void virtio_console_flush(struct virtio_console *con);

/* The next typed byte without waiting, or -1. Sends what was collected first, so a
 * prompt is out before its answer is read. */
int virtio_console_getc(struct virtio_console *con);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_VIRTIO_PCI_H */
