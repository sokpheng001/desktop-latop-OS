/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * QEMU fw_cfg over MMIO, written from QEMU's fw_cfg specification (docs/specs/fw_cfg.rst):
 * selector, data and DMA address registers, the file directory, and DMA writes. All
 * multi-byte values the device defines are big-endian.
 */

#include "drivers/fw_cfg.h"
#include "compiler.h"
#include "mmio.h"

/* Registers (MMIO interface, "Memory-Mapped I/O Interface"). */
#define FW_CFG_DATA	0x00u /* item bytes, in order */
#define FW_CFG_SELECTOR 0x08u /* 16-bit key, big-endian */
#define FW_CFG_DMA_HIGH 0x10u /* DMA descriptor address, high 32 bits, big-endian */
#define FW_CFG_DMA_LOW	0x14u /* low 32 bits; writing them starts the transfer */

/* Selector keys ("Selector Register"). */
#define FW_CFG_SIGNATURE   0x0000u /* reads "QEMU" */
#define FW_CFG_ID	   0x0001u /* feature bitmap, little-endian */
#define FW_CFG_FILE_DIR	   0x0019u /* file directory */
#define FW_CFG_FEATURE_DMA (1u << 1)

/* DMA descriptor control bits ("DMA Interface"). */
#define FW_CFG_DMA_ERROR	  (1u << 0)
#define FW_CFG_DMA_SELECT	  (1u << 3)
#define FW_CFG_DMA_WRITE	  (1u << 4)
#define FW_CFG_DMA_SELECTOR_SHIFT 16u

/* Polls of the DMA control word before giving up on the device. */
#define FW_CFG_DMA_POLLS 1000000u

struct fw_cfg_dma {
	u32 control; /* big-endian */
	u32 length;  /* big-endian */
	u64 address; /* big-endian */
};

static void select_item(struct fw_cfg *fw, u16 key)
{
	mmio_write16(fw->base + FW_CFG_SELECTOR, __builtin_bswap16(key));
}

static u8 read8(struct fw_cfg *fw)
{
	return mmio_read8(fw->base + FW_CFG_DATA);
}

/* The next n (at most 4) bytes of the selected item as a big-endian number. */
static u32 read_be(struct fw_cfg *fw, u32 n)
{
	u32 v = 0;

	while (n--)
		v = v << 8 | read8(fw);
	return v;
}

bool fw_cfg_probe(struct fw_cfg *fw, uptr base)
{
	static const char sig[] = "QEMU";

	fw->base = base;
	select_item(fw, FW_CFG_SIGNATURE);
	for (u32 i = 0; i < sizeof(sig) - 1; i++)
		if (read8(fw) != (u8)sig[i])
			return false;
	select_item(fw, FW_CFG_ID);

	/* The feature bitmap is the one little-endian value the device defines. */
	u32 features = read8(fw);

	return (features & FW_CFG_FEATURE_DMA) != 0;
}

bool fw_cfg_find(struct fw_cfg *fw, const char *name, u16 *select, u32 *size)
{
	select_item(fw, FW_CFG_FILE_DIR);

	u32 count = read_be(fw, 4);

	/* Entries: size (be32), select (be16), reserved (be16), then the name field. */
	for (u32 i = 0; i < count; i++) {
		u32 file_size = read_be(fw, 4);
		u16 key = (u16)read_be(fw, 2);
		bool match = true;

		(void)read_be(fw, 2); /* reserved */
		/* Read the whole name field, so the next entry starts in the right place. */
		for (u32 j = 0, ended = 0; j < FW_CFG_NAME_SIZE; j++) {
			char c = (char)read8(fw);

			if (ended)
				continue;
			if (c != name[j])
				match = false;
			if (c == '\0' || name[j] == '\0')
				ended = 1;
		}
		if (match) {
			*select = key;
			*size = file_size;
			return true;
		}
	}
	return false;
}

bool fw_cfg_write(struct fw_cfg *fw, u16 select, const void *buf, u32 len)
{
	static volatile struct fw_cfg_dma dma ATTR_ALIGNED(16);
	uptr pa = (uptr)&dma;

	dma.address = __builtin_bswap64((u64)(uptr)buf);
	dma.length = __builtin_bswap32(len);
	dma.control = __builtin_bswap32((u32)select << FW_CFG_DMA_SELECTOR_SHIFT |
					FW_CFG_DMA_SELECT | FW_CFG_DMA_WRITE);
	/* The descriptor and buffer must be in memory before the device is told to look. */
	mmio_barrier();
	mmio_write32(fw->base + FW_CFG_DMA_HIGH, __builtin_bswap32((u32)((u64)pa >> 32)));
	mmio_write32(fw->base + FW_CFG_DMA_LOW, __builtin_bswap32((u32)pa));

	/* The device clears the control word when done, keeping only the error bit. */
	for (u32 polls = 0; polls < FW_CFG_DMA_POLLS; polls++) {
		mmio_barrier();

		u32 control = __builtin_bswap32(dma.control);

		if (control & FW_CFG_DMA_ERROR)
			return false;
		if (control == 0)
			return true;
	}
	return false;
}
