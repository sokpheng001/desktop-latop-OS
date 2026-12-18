/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * VideoCore mailbox, written from the Raspberry Pi firmware wiki pages "Mailboxes",
 * "Accessing mailboxes" and "Mailbox property interface". Mailbox 0 carries answers
 * from the VideoCore to the ARM, mailbox 1 carries requests the other way. A request is
 * the bus address of a message (16-byte aligned) with the channel in the low 4 bits.
 */

#include "drivers/bcm_mbox.h"
#include "arch.h"
#include "compiler.h"
#include "mmio.h"

/* Registers, from the mailbox base. */
#define MBOX0_READ   0x00u /* VideoCore -> ARM */
#define MBOX0_STATUS 0x18u
#define MBOX1_WRITE  0x20u /* ARM -> VideoCore */
#define MBOX1_STATUS 0x38u
#define MBOX_FULL    (1u << 31)
#define MBOX_EMPTY   (1u << 30)

#define MBOX_CHANNEL_PROPERTY 8u /* property tags, ARM to VideoCore */
#define MBOX_CHANNEL_MASK     0xfu

/*
 * The VideoCore sees ARM RAM at bus address 0xc0000000 + physical address (the
 * uncached alias), and hands out bus addresses whose top two bits must be cleared to
 * get the ARM physical address.
 */
#define MBOX_BUS_ALIAS	0xc0000000u
#define MBOX_BUS_TO_ARM 0x3fffffffu

/* Polls of a status register before the mailbox is taken as dead. */
#define MBOX_POLLS 10000000u

/* Message and tag codes ("Mailbox property interface"). */
#define PROP_REQUEST	    0x00000000u
#define PROP_RESPONSE_OK    0x80000000u
#define PROP_TAG_RESPONSE   (1u << 31) /* set by the firmware in each tag it answered */
#define PROP_END	    0x00000000u
#define TAG_ALLOCATE_BUFFER 0x00040001u
#define TAG_GET_PITCH	    0x00040008u
#define TAG_SET_PHYS_SIZE   0x00048003u
#define TAG_SET_VIRT_SIZE   0x00048004u
#define TAG_SET_DEPTH	    0x00048005u
#define TAG_SET_PIXEL_ORDER 0x00048006u
#define TAG_SET_VIRT_OFFSET 0x00048009u
#define FB_DEPTH	    32u
/* Pixel order 0 ("BGR"): bytes blue, green, red, unused in memory, which is a
 * little-endian 32-bit 0x00RRGGBB. */
#define FB_PIXEL_ORDER_BGR  0u
#define FB_BUFFER_ALIGN	    4096u

static bool wait_clear(const struct bcm_mbox *mb, u32 reg, u32 bit)
{
	for (u32 i = 0; i < MBOX_POLLS; i++)
		if (!(mmio_read32(mb->base + reg) & bit))
			return true;
	return false;
}

bool bcm_mbox_property(const struct bcm_mbox *mb, u32 *buf)
{
	u32 msg = (u32)(uptr)buf | MBOX_BUS_ALIAS;

	if ((uptr)buf & MBOX_CHANNEL_MASK || (uptr)buf > MBOX_BUS_TO_ARM)
		return false;
	/* The VideoCore does not look in the ARM's caches. */
	arch_dcache_flush((uptr)buf, buf[0]);
	if (!wait_clear(mb, MBOX1_STATUS, MBOX_FULL))
		return false;
	mmio_write32(mb->base + MBOX1_WRITE, msg | MBOX_CHANNEL_PROPERTY);
	/* Answers to anything else (other channels or messages) are read and dropped. */
	for (u32 reads = 0;; reads++) {
		if (reads == MBOX_POLLS || !wait_clear(mb, MBOX0_STATUS, MBOX_EMPTY))
			return false;
		if (mmio_read32(mb->base + MBOX0_READ) == (msg | MBOX_CHANNEL_PROPERTY))
			break;
	}
	/* Drop any stale lines, so the firmware's answer is what gets read. */
	arch_dcache_flush((uptr)buf, buf[0]);
	return buf[1] == PROP_RESPONSE_OK;
}

/* Word offsets in the framebuffer message below. */
enum {
	FB_MSG_PHYS = 2,
	FB_MSG_VIRT = FB_MSG_PHYS + 5,
	FB_MSG_OFFSET = FB_MSG_VIRT + 5,
	FB_MSG_DEPTH = FB_MSG_OFFSET + 5,
	FB_MSG_ORDER = FB_MSG_DEPTH + 4,
	FB_MSG_ALLOC = FB_MSG_ORDER + 4,
	FB_MSG_PITCH = FB_MSG_ALLOC + 5,
	FB_MSG_END = FB_MSG_PITCH + 4,
	FB_MSG_WORDS = FB_MSG_END + 1,
};

/* Start tag at msg[at]: id, value buffer size, request code, then value words. */
static void tag(u32 *msg, int at, u32 id, u32 nvalues, u32 v0, u32 v1)
{
	msg[at] = id;
	msg[at + 1] = nvalues * 4u;
	msg[at + 2] = PROP_REQUEST;
	msg[at + 3] = v0;
	if (nvalues > 1)
		msg[at + 4] = v1;
}

/* The tag at msg[at] was answered by the firmware. */
static bool answered(const u32 *msg, int at)
{
	return (msg[at + 2] & PROP_TAG_RESPONSE) != 0;
}

bool bcm_mbox_framebuffer(const struct bcm_mbox *mb, u32 width, u32 height, struct fb *out,
			  usize *size)
{
	static u32 msg[FB_MSG_WORDS] ATTR_ALIGNED(16);

	msg[0] = sizeof(msg);
	msg[1] = PROP_REQUEST;
	tag(msg, FB_MSG_PHYS, TAG_SET_PHYS_SIZE, 2, width, height);
	tag(msg, FB_MSG_VIRT, TAG_SET_VIRT_SIZE, 2, width, height);
	tag(msg, FB_MSG_OFFSET, TAG_SET_VIRT_OFFSET, 2, 0, 0);
	tag(msg, FB_MSG_DEPTH, TAG_SET_DEPTH, 1, FB_DEPTH, 0);
	tag(msg, FB_MSG_ORDER, TAG_SET_PIXEL_ORDER, 1, FB_PIXEL_ORDER_BGR, 0);
	tag(msg, FB_MSG_ALLOC, TAG_ALLOCATE_BUFFER, 2, FB_BUFFER_ALIGN, 0);
	tag(msg, FB_MSG_PITCH, TAG_GET_PITCH, 1, 0, 0);
	msg[FB_MSG_END] = PROP_END;

	if (!bcm_mbox_property(mb, msg))
		return false;
	for (int at = FB_MSG_PHYS; at < FB_MSG_END;)
		if (!answered(msg, at))
			return false;
		else
			at += 3 + (int)(msg[at + 1] / 4u);

	u32 base = msg[FB_MSG_ALLOC + 3] & MBOX_BUS_TO_ARM;
	u32 bytes = msg[FB_MSG_ALLOC + 4];
	u32 pitch = msg[FB_MSG_PITCH + 3];

	/* Use the framebuffer only if it is exactly what was asked for. */
	if (msg[FB_MSG_PHYS + 3] != width || msg[FB_MSG_PHYS + 4] != height ||
	    msg[FB_MSG_DEPTH + 3] != FB_DEPTH || msg[FB_MSG_ORDER + 3] != FB_PIXEL_ORDER_BGR ||
	    base == 0 || pitch < width * FB_BYTES_PER_PIXEL || (u64)pitch * height > bytes)
		return false;
	out->base = base;
	out->width = width;
	out->height = height;
	out->stride = pitch;
	*size = bytes;
	return true;
}
