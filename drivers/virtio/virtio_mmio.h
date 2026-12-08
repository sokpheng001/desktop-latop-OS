/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * virtio-mmio transport internals and the split virtqueue layout, shared by the virtio
 * device drivers in this folder and the PCI transport (drivers/virtio_pci/) (OASIS
 * "Virtual I/O Device (VIRTIO) Version 1.2"; section numbers refer to it).
 */

#ifndef OS001_DRIVERS_VIRTIO_MMIO_H
#define OS001_DRIVERS_VIRTIO_MMIO_H

#include "drivers/virtio.h"
#include "types.h"

/* MMIO register offsets (4.2.2). */
#define VIRTIO_MMIO_MAGIC	      0x000
#define VIRTIO_MMIO_VERSION	      0x004
#define VIRTIO_MMIO_DEVICE_ID	      0x008
#define VIRTIO_MMIO_DEVICE_FEATURES   0x010
#define VIRTIO_MMIO_DEVICE_FEAT_SEL   0x014
#define VIRTIO_MMIO_DRIVER_FEATURES   0x020
#define VIRTIO_MMIO_DRIVER_FEAT_SEL   0x024
#define VIRTIO_MMIO_QUEUE_SEL	      0x030
#define VIRTIO_MMIO_QUEUE_NUM_MAX     0x034
#define VIRTIO_MMIO_QUEUE_NUM	      0x038
#define VIRTIO_MMIO_QUEUE_READY	      0x044
#define VIRTIO_MMIO_QUEUE_NOTIFY      0x050
#define VIRTIO_MMIO_INTERRUPT_STATUS  0x060
#define VIRTIO_MMIO_INTERRUPT_ACK     0x064
#define VIRTIO_MMIO_STATUS	      0x070
#define VIRTIO_MMIO_QUEUE_DESC_LOW    0x080
#define VIRTIO_MMIO_QUEUE_DESC_HIGH   0x084
#define VIRTIO_MMIO_QUEUE_DRIVER_LOW  0x090 /* the available ring */
#define VIRTIO_MMIO_QUEUE_DRIVER_HIGH 0x094
#define VIRTIO_MMIO_QUEUE_DEVICE_LOW  0x0a0 /* the used ring */
#define VIRTIO_MMIO_QUEUE_DEVICE_HIGH 0x0a4
#define VIRTIO_MMIO_CONFIG_GENERATION 0x0fc
#define VIRTIO_MMIO_CONFIG	      0x100

#define VIRTIO_MMIO_MAGIC_VALUE 0x74726976u /* "virt" in little-endian */
#define VIRTIO_MMIO_VERSION_2	2u

/* Device status bits (2.1). Writing 0 resets the device. */
#define VIRTIO_STATUS_ACKNOWLEDGE 1u
#define VIRTIO_STATUS_DRIVER	  2u
#define VIRTIO_STATUS_DRIVER_OK	  4u
#define VIRTIO_STATUS_FEATURES_OK 8u
#define VIRTIO_STATUS_FAILED	  128u

/* Feature bits: 64 bits, read and written as two 32-bit halves selected by *_SEL. */
#define VIRTIO_F_VERSION_1 32u /* the device follows this spec, not the legacy one (6) */

/* The block device's only queue, "requestq" (5.2.2). */
#define VIRTQ_BLK_REQUESTQ 0u

/* Entries in every queue these drivers set up. */
#define VIRTQ_SIZE VIRTIO_BLK_QUEUE_SIZE

/*
 * Split virtqueue (2.7): a descriptor table, the available ring (driver to device) and
 * the used ring (device to driver), all little-endian, here packed into one page with
 * the request header and status byte after them. Offsets meet each part's alignment
 * (16, 2 and 4 bytes, 2.7.2) and fit VIRTQ_SIZE entries.
 */
struct virtq_desc {
	u64 addr; /* physical address of the buffer */
	u32 len;
	u16 flags;
	u16 next; /* next descriptor in the chain, if VIRTQ_DESC_F_NEXT */
};

struct virtq_avail {
	u16 flags;
	u16 idx; /* where the driver puts the next entry (free-running) */
	u16 ring[VIRTQ_SIZE];
};

struct virtq_used_elem {
	u32 id; /* head descriptor of the finished chain */
	u32 len;
};

struct virtq_used {
	u16 flags;
	u16 idx; /* where the device puts the next entry (free-running) */
	struct virtq_used_elem ring[VIRTQ_SIZE];
};

#define VIRTQ_DESC_F_NEXT  1u /* the chain continues at next */
#define VIRTQ_DESC_F_WRITE 2u /* the device writes this buffer (otherwise it reads it) */

/* Offsets of the queue parts in the queue's page; the rest of the page, from
 * QUEUE_OFF_FREE on, is free for the driver's own buffers. */
#define QUEUE_OFF_DESC	0u
#define QUEUE_OFF_AVAIL 256u
#define QUEUE_OFF_USED	512u
#define QUEUE_OFF_FREE	1024u

/*
 * Driver initialisation, steps 1-6 of 3.1.1: reset, acknowledge, and accept the
 * features in wanted that the device offers (VERSION_1 is required). *offered gets
 * what the device offers. Returns false, with the device marked FAILED, if it does
 * not offer VERSION_1 or refuses the result.
 */
bool virtio_mmio_negotiate(uptr base, u64 wanted, u64 *offered);

/*
 * Step 7: set up queue q with VIRTQ_SIZE entries in the zeroed page at page (parts at
 * the QUEUE_OFF_* offsets). Returns false, marking the device FAILED, if the queue is
 * already in use or smaller than VIRTQ_SIZE.
 */
bool virtio_mmio_setup_queue(uptr base, u32 q, uptr page);

/* Step 8: tell the device the driver is ready (DRIVER_OK). */
void virtio_mmio_driver_ok(uptr base);

/* Input devices, shared with the PCI transport (drivers/virtio/virtio_input.c). */

#define VIRTIO_INPUT_EVENTQ 0u /* device to driver (5.8.2) */

/* Whether the input device whose configuration block is at cfg is a keyboard (it reports
 * letter keys); if so its name is copied into in->name. Call after FEATURES_OK. */
bool virtio_input_identify(uptr cfg, struct virtio_input *in);

/* Allocate and fill in->queue (one page) with event buffers, all given to the device.
 * Returns false if out of memory. */
bool virtio_input_fill_queue(struct virtio_input *in);

/* Notify the device of the buffers, once the queue is set up and DRIVER_OK is set. */
void virtio_input_start(struct virtio_input *in);

#endif /* OS001_DRIVERS_VIRTIO_MMIO_H */
