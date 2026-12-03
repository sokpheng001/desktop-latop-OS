/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * virtio input device (OASIS virtio 1.2, section 5.8) used as a keyboard. The device
 * writes one 8-byte event into each buffer the driver offers on the event queue; the
 * driver hands every buffer straight back after reading it, so the queue stays full.
 */

#include "drivers/virtio.h"
#include "irq.h"
#include "keyboard.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"
#include "virtio_mmio.h"

/* Configuration space (5.8.4): select and subsel pick what the data field holds. */
#define VIRTIO_INPUT_CFG_SELECT	 0x00u
#define VIRTIO_INPUT_CFG_SUBSEL	 0x01u
#define VIRTIO_INPUT_CFG_SIZE	 0x02u
#define VIRTIO_INPUT_CFG_DATA	 0x08u
#define VIRTIO_INPUT_CFG_ID_NAME 0x01u /* data: the name, a string */
#define VIRTIO_INPUT_CFG_EV_BITS 0x11u /* data: bitmap of the codes of event type subsel */

#define VIRTIO_INPUT_EVENTQ 0u /* device to driver (5.8.2) */

/* Event types (5.8.6, the evdev numbering): a key, or the end of a group of events. */
#define EV_KEY 0x01u

/* One event, little-endian (5.8.6). */
struct virtio_input_event {
	u16 type;
	u16 code;
	u32 value; /* for keys: 0 released, 1 pressed, 2 repeated */
};

#define EVENT_SIZE    sizeof(struct virtio_input_event)
#define QUEUE_OFF_EVT QUEUE_OFF_FREE

/* Choose what the configuration data field shows; returns its size in bytes. */
static u32 config_select(uptr base, u8 select, u8 subsel)
{
	mmio_write8(base + VIRTIO_MMIO_CONFIG + VIRTIO_INPUT_CFG_SELECT, select);
	mmio_write8(base + VIRTIO_MMIO_CONFIG + VIRTIO_INPUT_CFG_SUBSEL, subsel);
	return mmio_read8(base + VIRTIO_MMIO_CONFIG + VIRTIO_INPUT_CFG_SIZE);
}

static u8 config_data(uptr base, u32 i)
{
	return mmio_read8(base + VIRTIO_MMIO_CONFIG + VIRTIO_INPUT_CFG_DATA + i);
}

/* The device reports key code code (bit code of the EV_KEY bitmap is set). */
static bool has_key(uptr base, u32 code)
{
	u32 size = config_select(base, VIRTIO_INPUT_CFG_EV_BITS, EV_KEY);

	return code / 8 < size && (config_data(base, code / 8) >> (code % 8) & 1u);
}

/* Hand descriptor id (its event buffer) to the device. */
static void give(struct virtio_input *in, u16 id)
{
	volatile struct virtq_avail *avail = (void *)(in->queue + QUEUE_OFF_AVAIL);

	avail->ring[in->avail_idx % VIRTQ_SIZE] = id;
	/* The ring entry must be visible before the index that publishes it (2.7.13.3). */
	mmio_order();
	avail->idx = ++in->avail_idx;
}

/* Read every event the device has written, and give each buffer back. */
static void input_irq(u32 irq, void *ctx)
{
	struct virtio_input *in = ctx;
	volatile struct virtq_used *used = (void *)(in->queue + QUEUE_OFF_USED);

	(void)irq;
	/* Acknowledge first: an event arriving while we work raises a new interrupt. */
	mmio_write32(in->base + VIRTIO_MMIO_INTERRUPT_ACK,
		     mmio_read32(in->base + VIRTIO_MMIO_INTERRUPT_STATUS));
	/* At most one pass over the ring: only VIRTQ_SIZE buffers are ever posted, so a
	 * device that keeps moving its index cannot hold the CPU in this handler. */
	for (u32 n = 0; in->used_idx != used->idx && n < VIRTQ_SIZE; n++) {
		/* Read the entry only after seeing the index that published it. */
		mmio_order();

		u32 id = used->ring[in->used_idx % VIRTQ_SIZE].id % VIRTQ_SIZE;
		const volatile struct virtio_input_event *ev =
		    (void *)(in->queue + QUEUE_OFF_EVT + id * EVENT_SIZE);

		if (ev->type == EV_KEY) {
			in->events++;
			keyboard_event(ev->code, ev->value != 0);
		}
		in->used_idx++;
		give(in, (u16)id);
	}
	/* The new available index must be visible before the notification (2.7.13.4). */
	mmio_barrier();
	mmio_write32(in->base + VIRTIO_MMIO_QUEUE_NOTIFY, VIRTIO_INPUT_EVENTQ);
}

bool virtio_input_probe(uptr base, u32 irq, struct virtio_input *in)
{
	u64 offered;

	if (mmio_read32(base + VIRTIO_MMIO_MAGIC) != VIRTIO_MMIO_MAGIC_VALUE ||
	    mmio_read32(base + VIRTIO_MMIO_VERSION) != VIRTIO_MMIO_VERSION_2 ||
	    mmio_read32(base + VIRTIO_MMIO_DEVICE_ID) != VIRTIO_ID_INPUT)
		return false;
	/* The configuration may be written (select, subsel) only after feature
	 * negotiation (3.1.1, step 7); a device that is not a keyboard is reset again. */
	if (!virtio_mmio_negotiate(base, 0, &offered))
		return false;
	if (!has_key(base, KEY_A)) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}

	u32 len = config_select(base, VIRTIO_INPUT_CFG_ID_NAME, 0);

	if (len > VIRTIO_INPUT_NAME_SIZE - 1)
		len = VIRTIO_INPUT_NAME_SIZE - 1;
	for (u32 i = 0; i < len; i++)
		in->name[i] = (char)config_data(base, i);
	in->name[len] = '\0';
	in->base = base;
	in->irq = irq;
	in->avail_idx = 0;
	in->used_idx = 0;
	in->events = 0;
	in->queue = pmm_alloc_page();
	if (!in->queue) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}
	memset((void *)in->queue, 0, PMM_PAGE_SIZE);

	/* Every descriptor is one event buffer the device writes. */
	volatile struct virtq_desc *desc = (void *)(in->queue + QUEUE_OFF_DESC);

	for (u16 i = 0; i < VIRTQ_SIZE; i++) {
		desc[i].addr = (u64)(in->queue + QUEUE_OFF_EVT + i * EVENT_SIZE);
		desc[i].len = EVENT_SIZE;
		desc[i].flags = VIRTQ_DESC_F_WRITE;
		give(in, i);
	}
	if (!virtio_mmio_setup_queue(base, VIRTIO_INPUT_EVENTQ, in->queue) ||
	    !irq_register(irq, input_irq, in)) {
		pmm_free_page(in->queue);
		in->queue = 0;
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}
	virtio_mmio_driver_ok(base);
	mmio_barrier();
	mmio_write32(base + VIRTIO_MMIO_QUEUE_NOTIFY, VIRTIO_INPUT_EVENTQ);
	return true;
}
