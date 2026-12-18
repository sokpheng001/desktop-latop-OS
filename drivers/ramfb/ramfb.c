/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * QEMU ramfb. The device takes one 28-byte configuration through fw_cfg, all fields
 * big-endian: framebuffer address (64-bit), pixel format as a DRM fourcc code, flags,
 * width, height and stride (32-bit each). The pixel format is XRGB8888, whose DRM
 * fourcc code is the characters "XR24" packed first-lowest into 32 bits.
 */

#include "drivers/ramfb.h"
#include "lib/string.h"
#include "pmm.h"

#define RAMFB_FILE	  "etc/ramfb"
#define RAMFB_CFG_SIZE	  28u
#define RAMFB_FOURCC_XR24 0x34325258u /* 'X' 'R' '2' '4', first character lowest */

static void put_be32(u8 *p, u32 v)
{
	p[0] = (u8)(v >> 24);
	p[1] = (u8)(v >> 16);
	p[2] = (u8)(v >> 8);
	p[3] = (u8)v;
}

bool ramfb_init(struct fw_cfg *fw, u32 width, u32 height, struct fb *out)
{
	u16 select;
	u32 size;

	if (!fw_cfg_find(fw, RAMFB_FILE, &select, &size) || size != RAMFB_CFG_SIZE)
		return false;

	u32 stride = width * FB_BYTES_PER_PIXEL;
	usize pages = ((usize)stride * height + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
	uptr pixels = pmm_alloc_pages(pages);

	if (!pixels)
		return false;
	memset((void *)pixels, 0, pages * PMM_PAGE_SIZE);

	/* Built in place: the device reads it by DMA during fw_cfg_write. */
	static u8 cfg[RAMFB_CFG_SIZE];

	put_be32(cfg, (u32)((u64)pixels >> 32));
	put_be32(cfg + 4, (u32)pixels);
	put_be32(cfg + 8, RAMFB_FOURCC_XR24);
	put_be32(cfg + 12, 0); /* flags */
	put_be32(cfg + 16, width);
	put_be32(cfg + 20, height);
	put_be32(cfg + 24, stride);
	if (!fw_cfg_write(fw, select, cfg, RAMFB_CFG_SIZE)) {
		pmm_free_pages(pixels, pages);
		return false;
	}
	out->base = pixels;
	out->width = width;
	out->height = height;
	out->stride = stride;
	return true;
}
