/*
 * Project: Wyrm OS
 * Date: 2026-11-27
 * Authors: kwan, oda, sokpheng001
 *
 * virtio-mmio transport, block and input device setup, written from OASIS "Virtual I/O
 * Device (VIRTIO) Version 1.2" (section numbers below refer to it). Only the
 * version 2 ("modern") register layout is supported. Every register is little-endian,
 * which is also the CPU's byte order on our targets.
 */

#include "arch.h"
#include "drivers/virtio.h"
#include "irq.h"
#include "virtio_mmio.h"
#include "mmio.h"
#include "pmm.h"

#define CONFIG_READ_TRIES 100

/* Block device feature bits (5.2.3). */
#define VIRTIO_BLK_F_RO 5u /* the block device is read-only (5.2.3) */

/* Block device configuration space (5.2.4): capacity in sectors, a 64-bit field. */
#define VIRTIO_BLK_CFG_CAPACITY 0x00

static void write_addr(uptr base, u32 low_reg, u64 addr)
{
	mmio_write32(base + low_reg, (u32)addr);
	mmio_write32(base + low_reg + 4, (u32)(addr >> 32));
}

static u64 read_features(uptr base)
{
	mmio_write32(base + VIRTIO_MMIO_DEVICE_FEAT_SEL, 1);
	u64 hi = mmio_read32(base + VIRTIO_MMIO_DEVICE_FEATURES);

	mmio_write32(base + VIRTIO_MMIO_DEVICE_FEAT_SEL, 0);
	return (hi << 32) | mmio_read32(base + VIRTIO_MMIO_DEVICE_FEATURES);
}

static void write_features(uptr base, u64 features)
{
	mmio_write32(base + VIRTIO_MMIO_DRIVER_FEAT_SEL, 0);
	mmio_write32(base + VIRTIO_MMIO_DRIVER_FEATURES, (u32)features);
	mmio_write32(base + VIRTIO_MMIO_DRIVER_FEAT_SEL, 1);
	mmio_write32(base + VIRTIO_MMIO_DRIVER_FEATURES, (u32)(features >> 32));
}

/*
 * A 64-bit configuration field, read as two 32-bit halves. The device may change its
 * configuration between the two reads, so read until the generation counter is the
 * same before and after (4.2.2.2, 2.5.1).
 */
static u64 read_config64(uptr base, u32 offset)
{
	/* A device whose configuration never holds still is not waited for forever: after
	 * this many tries its value reads as 0 (no capacity, no features). */
	for (int tries = 0; tries < CONFIG_READ_TRIES; tries++) {
		u32 gen = mmio_read32(base + VIRTIO_MMIO_CONFIG_GENERATION);
		u64 v = mmio_read32(base + VIRTIO_MMIO_CONFIG + offset);

		v |= (u64)mmio_read32(base + VIRTIO_MMIO_CONFIG + offset + 4) << 32;
		if (gen == mmio_read32(base + VIRTIO_MMIO_CONFIG_GENERATION))
			return v;
	}
	return 0;
}

bool virtio_mmio_negotiate(uptr base, u64 wanted, u64 *offered)
{
	u32 status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;

	mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
	mmio_write32(base + VIRTIO_MMIO_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
	mmio_write32(base + VIRTIO_MMIO_STATUS, status);

	*offered = read_features(base);
	if (!(*offered & (1ull << VIRTIO_F_VERSION_1))) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, status | VIRTIO_STATUS_FAILED);
		return false;
	}
	write_features(base, *offered & (wanted | (1ull << VIRTIO_F_VERSION_1)));
	mmio_write32(base + VIRTIO_MMIO_STATUS, status | VIRTIO_STATUS_FEATURES_OK);
	/* The device clears FEATURES_OK if it cannot work with what we accepted. */
	if (!(mmio_read32(base + VIRTIO_MMIO_STATUS) & VIRTIO_STATUS_FEATURES_OK)) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, status | VIRTIO_STATUS_FAILED);
		return false;
	}
	return true;
}

static void mark_failed(uptr base)
{
	mmio_write32(base + VIRTIO_MMIO_STATUS,
		     mmio_read32(base + VIRTIO_MMIO_STATUS) | VIRTIO_STATUS_FAILED);
}

bool virtio_mmio_setup_queue(uptr base, u32 q, uptr page)
{
	mmio_write32(base + VIRTIO_MMIO_QUEUE_SEL, q);
	if (mmio_read32(base + VIRTIO_MMIO_QUEUE_READY) != 0 ||
	    mmio_read32(base + VIRTIO_MMIO_QUEUE_NUM_MAX) < VIRTQ_SIZE) {
		mark_failed(base);
		return false;
	}
	mmio_write32(base + VIRTIO_MMIO_QUEUE_NUM, VIRTQ_SIZE);
	write_addr(base, VIRTIO_MMIO_QUEUE_DESC_LOW, page + QUEUE_OFF_DESC);
	write_addr(base, VIRTIO_MMIO_QUEUE_DRIVER_LOW, page + QUEUE_OFF_AVAIL);
	write_addr(base, VIRTIO_MMIO_QUEUE_DEVICE_LOW, page + QUEUE_OFF_USED);
	mmio_write32(base + VIRTIO_MMIO_QUEUE_READY, 1);
	return true;
}

void virtio_mmio_driver_ok(uptr base)
{
	mmio_write32(base + VIRTIO_MMIO_STATUS,
		     mmio_read32(base + VIRTIO_MMIO_STATUS) | VIRTIO_STATUS_DRIVER_OK);
}

/*
 * Block device: features VERSION_1 and the read-only flag, then the request queue in
 * one zeroed page, with the request header and status byte after the rings.
 */
static bool blk_init(uptr base, struct virtio_blk *blk)
{
	u64 offered;

	if (!virtio_mmio_negotiate(base, 1ull << VIRTIO_BLK_F_RO, &offered))
		return false;
	blk->base = base;
	blk->sectors = read_config64(base, VIRTIO_BLK_CFG_CAPACITY);
	blk->read_only = (offered & (1ull << VIRTIO_BLK_F_RO)) != 0;
	blk->avail_idx = 0;
	blk->used_idx = 0;
	blk->failed = false;
	blk->pci = false;
	blk->queue = pmm_alloc_page();
	if (!blk->queue) {
		mark_failed(base);
		return false;
	}
	for (usize i = 0; i < PMM_PAGE_SIZE; i++)
		((volatile u8 *)blk->queue)[i] = 0;
	if (!virtio_mmio_setup_queue(base, VIRTQ_BLK_REQUESTQ, blk->queue)) {
		pmm_free_page(blk->queue);
		blk->queue = 0;
		return false;
	}
	virtio_mmio_driver_ok(base);
	return true;
}

int virtio_mmio_probe(uptr base, u32 irq, struct virtio_blk *blk)
{
	if (mmio_read32(base + VIRTIO_MMIO_MAGIC) != VIRTIO_MMIO_MAGIC_VALUE ||
	    mmio_read32(base + VIRTIO_MMIO_VERSION) != VIRTIO_MMIO_VERSION_2)
		return -1;

	u32 id = mmio_read32(base + VIRTIO_MMIO_DEVICE_ID);

	if (id == VIRTIO_ID_BLOCK && blk) {
		if (!blk_init(base, blk))
			return -1;
		blk->irq = irq;
	}
	return (int)id;
}

/* MMIO: read every event the device has written, and give each buffer back. */
static void input_irq(u32 irq, void *ctx)
{
	struct virtio_input *in = ctx;

	(void)irq;
	/* Acknowledge first: an event arriving while we work raises a new interrupt. */
	mmio_write32(in->base + VIRTIO_MMIO_INTERRUPT_ACK,
		     mmio_read32(in->base + VIRTIO_MMIO_INTERRUPT_STATUS));
	virtio_input_poll(in);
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
	*in = (struct virtio_input){0};
	if (!virtio_input_identify(base + VIRTIO_MMIO_CONFIG, in)) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}
	in->base = base;
	in->irq = irq;
	if (!virtio_input_fill_queue(in)) {
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}
	if (!virtio_mmio_setup_queue(base, VIRTIO_INPUT_EVENTQ, in->queue) ||
	    !irq_register(irq, input_irq, in)) {
		pmm_free_page(in->queue);
		in->queue = 0;
		mmio_write32(base + VIRTIO_MMIO_STATUS, 0);
		return false;
	}
	virtio_mmio_driver_ok(base);
	virtio_input_start(in);
	return true;
}
