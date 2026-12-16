/*
 * Project: OS-001
 * Date: 2026-11-27
 * Authors: kwan, oda, sokpheng001
 *
 * virtio devices over the MMIO transport (OASIS "Virtual I/O Device (VIRTIO)
 * Version 1.2", section 4.2), as found on QEMU's virt board; block and input devices also
 * over PCI
 * (include/drivers/virtio_pci.h).
 */

#ifndef OS001_DRIVERS_VIRTIO_H
#define OS001_DRIVERS_VIRTIO_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Device IDs (spec 5). 0 means an empty slot. */
#define VIRTIO_ID_NONE	  0u
#define VIRTIO_ID_BLOCK	  2u
#define VIRTIO_ID_CONSOLE 3u
#define VIRTIO_ID_ENTROPY 4u
#define VIRTIO_ID_INPUT	  18u

/* Bytes in one block-device sector: capacity and requests count in these (spec 5.2.4). */
#define VIRTIO_BLK_SECTOR_SIZE 512u

/* Entries in the block device's request queue (a power of two, spec 2.7). */
#define VIRTIO_BLK_QUEUE_SIZE 8u

/* A block device found and made ready by virtio_mmio_probe. */
struct virtio_blk {
	uptr base;	/* MMIO registers */
	u32 irq;	/* interrupt number at the board's interrupt controller */
	u64 sectors;	/* capacity in VIRTIO_BLK_SECTOR_SIZE sectors */
	bool read_only; /* the device refuses writes (VIRTIO_BLK_F_RO) */
	uptr queue;	/* one page: descriptors, rings, request header and status */
	u16 avail_idx;	/* requests handed to the device so far (wraps) */
	u16 used_idx;	/* requests the device has completed so far (wraps) */
	bool failed;	/* a request was never answered: the device is not used again */
	bool pci;	/* on the PCI transport: notified and acknowledged through... */
	uptr notify;	/* ...the request queue's notify address (16-bit writes) */
	uptr isr;	/* ...and the ISR status byte (read to clear) */
};

/*
 * Look at the virtio-mmio slot at base. Returns its device ID (VIRTIO_ID_NONE for an
 * empty slot), or -1 if there is no virtio device there or it uses the legacy
 * (version 1) interface. A block device is reset, its features negotiated and its
 * request queue set up, and its details are stored in *blk (if blk is not NULL);
 * other devices are left untouched.
 */
int virtio_mmio_probe(uptr base, u32 irq, struct virtio_blk *blk);

/*
 * Read (write = false) or write count sectors starting at sector, to or from buf.
 * buf is a kernel address of count * VIRTIO_BLK_SECTOR_SIZE bytes; the device reaches
 * it by DMA, so it must be physically contiguous (any kernel address is: the kernel's
 * map is an identity map). Waits for the device. Returns 0, or -1 if the range is
 * outside the disk, the disk is read-only for a write, or the device reports an error.
 */
int virtio_blk_rw(struct virtio_blk *blk, u64 sector, void *buf, u32 count, bool write);

/* Longest input device name kept, including the terminating NUL. */
#define VIRTIO_INPUT_NAME_SIZE 32u

/* A keyboard found by virtio_input_probe. */
struct virtio_input {
	uptr base;     /* MMIO registers */
	u32 irq;       /* interrupt number at the board's interrupt controller */
	uptr queue;    /* one page: the event queue and its event buffers */
	u16 avail_idx; /* buffers handed to the device so far (wraps) */
	u16 used_idx;  /* buffers the device has filled so far (wraps) */
	char name[VIRTIO_INPUT_NAME_SIZE]; /* the device's name, e.g. "QEMU Virtio Keyboard" */
	u64 events;			   /* key events received */
	bool pci;    /* on the PCI transport: polled, and notified through... */
	uptr notify; /* ...the event queue's notify address (16-bit writes) */
};

/*
 * Set up the virtio input device at base (VIRTIO_ID_INPUT) if it is a keyboard (it
 * reports letter keys): its event queue is filled with buffers and its interrupt irq
 * registered, so every key press and release goes to keyboard_event (keyboard.h).
 * Returns false, leaving the device alone, if it is not a keyboard or cannot be set up.
 */
bool virtio_input_probe(uptr base, u32 irq, struct virtio_input *in);

/*
 * Read every key event the device has written since the last call, pass each to
 * keyboard_event, and hand the buffers back. The MMIO transport calls it from the
 * device's interrupt; on PCI (polled) the board calls it from the timer tick.
 */
void virtio_input_poll(struct virtio_input *in);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_VIRTIO_H */
