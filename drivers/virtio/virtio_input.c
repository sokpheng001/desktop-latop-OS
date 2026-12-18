/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * virtio input device (OASIS virtio 1.2, section 5.8) used as a keyboard. The device
 * writes one 8-byte event into each buffer the driver offers on the event queue; the
 * driver hands every buffer straight back after reading it, so the queue stays full.
 * The same code serves the MMIO transport (virt board, interrupts) and the PCI
 * transport (drivers/virtio_pci/, polled from the timer tick on the PC).
 */

#include "drivers/virtio.h"
#include "keyboard.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"
#include "virtio_mmio.h"

/* Configuration space (5.8.4), at cfg: VIRTIO_MMIO_CONFIG on MMIO, the device
 * configuration block on PCI: select and subsel pick what the data field holds. */
#define VIRTIO_INPUT_CFG_SELECT	  0x00u
#define VIRTIO_INPUT_CFG_SUBSEL	  0x01u
#define VIRTIO_INPUT_CFG_SIZE	  0x02u
#define VIRTIO_INPUT_CFG_DATA	  0x08u
#define VIRTIO_INPUT_CFG_DATA_MAX 128u	/* bytes in the data field */
#define VIRTIO_INPUT_CFG_ID_NAME  0x01u /* data: the name, a string */
#define VIRTIO_INPUT_CFG_EV_BITS  0x11u /* data: bitmap of the codes of event type subsel */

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

/* Choose what the configuration data field shows; returns its size in bytes, at most
 * VIRTIO_INPUT_CFG_DATA_MAX (a device claiming more is not believed). */
static u32 config_select(uptr cfg, u8 select, u8 subsel)
{
	mmio_write8(cfg + VIRTIO_INPUT_CFG_SELECT, select);
	mmio_write8(cfg + VIRTIO_INPUT_CFG_SUBSEL, subsel);

	u32 size = mmio_read8(cfg + VIRTIO_INPUT_CFG_SIZE);

	return size < VIRTIO_INPUT_CFG_DATA_MAX ? size : VIRTIO_INPUT_CFG_DATA_MAX;
}

static u8 config_data(uptr cfg, u32 i)
{
	return mmio_read8(cfg + VIRTIO_INPUT_CFG_DATA + i);
}

/* The device reports key code code (bit code of the EV_KEY bitmap is set). */
static bool has_key(uptr cfg, u32 code)
{
	u32 size = config_select(cfg, VIRTIO_INPUT_CFG_EV_BITS, EV_KEY);

	return code / 8 < size && (config_data(cfg, code / 8) >> (code % 8) & 1u);
}

bool virtio_input_identify(uptr cfg, struct virtio_input *in)
{
	if (!has_key(cfg, KEY_A))
		return false;

	u32 len = config_select(cfg, VIRTIO_INPUT_CFG_ID_NAME, 0);

	if (len > VIRTIO_INPUT_NAME_SIZE - 1)
		len = VIRTIO_INPUT_NAME_SIZE - 1;
	for (u32 i = 0; i < len; i++)
		in->name[i] = (char)config_data(cfg, i);
	in->name[len] = '\0';
	return true;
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

/* Tell the device new buffers are on the event queue. */
static void notify(struct virtio_input *in)
{
	/* The new available index must be visible before the notification (2.7.13.4). */
	mmio_barrier();
	if (in->pci)
		mmio_write16(in->notify, VIRTIO_INPUT_EVENTQ);
	else
		mmio_write32(in->base + VIRTIO_MMIO_QUEUE_NOTIFY, VIRTIO_INPUT_EVENTQ);
}

void virtio_input_poll(struct virtio_input *in)
{
	volatile struct virtq_used *used = (void *)(in->queue + QUEUE_OFF_USED);
	u32 n = 0;

	if (!in->queue)
		return;
	/* At most one pass over the ring: only VIRTQ_SIZE buffers are ever posted, so a
	 * device that keeps moving its index cannot hold the CPU in this handler. */
	for (; in->used_idx != used->idx && n < VIRTQ_SIZE; n++) {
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
	if (n)
		notify(in);
}

bool virtio_input_fill_queue(struct virtio_input *in)
{
	in->avail_idx = 0;
	in->used_idx = 0;
	in->events = 0;
	in->queue = pmm_alloc_page();
	if (!in->queue)
		return false;
	memset((void *)in->queue, 0, PMM_PAGE_SIZE);

	/* Every descriptor is one event buffer the device writes. */
	volatile struct virtq_desc *desc = (void *)(in->queue + QUEUE_OFF_DESC);

	for (u16 i = 0; i < VIRTQ_SIZE; i++) {
		desc[i].addr = (u64)(in->queue + QUEUE_OFF_EVT + i * EVENT_SIZE);
		desc[i].len = EVENT_SIZE;
		desc[i].flags = VIRTQ_DESC_F_WRITE;
		give(in, i);
	}
	return true;
}

void virtio_input_start(struct virtio_input *in)
{
	notify(in);
}
