/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * What the UEFI loaders hand the kernel: the memory map, the screen and where the
 * kernel was loaded. A loader fills it in after leaving the firmware and passes its
 * address: the x86_64 loader (boot/uefi/) as the kernel entry's first argument, the
 * AArch64 loader (boot/uefi-aarch64/) in x1, next to the device tree in x0.
 */

#ifndef OS001_BOOT_INFO_H
#define OS001_BOOT_INFO_H

#include "types.h"

#ifndef __ASSEMBLY__

/* "OS001BI1": a boot_info really came from our loader, in this layout. */
#define BOOT_INFO_MAGIC 0x314942313030534full

/* Most memory regions passed (more are merged into the last or dropped). */
#define BOOT_INFO_MAX_REGIONS 128u

/* Memory region types, simplified from the UEFI memory map. */
enum boot_mem_type {
	BOOT_MEM_USABLE = 1,	   /* free RAM, including what the firmware used while booting */
	BOOT_MEM_LOADER = 2,	   /* the kernel, the loader and this structure: in use */
	BOOT_MEM_ACPI_RECLAIM = 3, /* ACPI tables: usable once they have been read */
	BOOT_MEM_ACPI_NVS = 4,	   /* kept for the firmware */
	BOOT_MEM_RESERVED = 5,	   /* anything else: never touched */
};

struct boot_mem_region {
	u64 base;
	u64 size;
	u32 type; /* enum boot_mem_type */
	u32 reserved;
};

/* Screen pixel formats. */
enum boot_fb_format {
	BOOT_FB_NONE = 0,
	BOOT_FB_XRGB8888 = 1, /* 32-bit 0x00RRGGBB, little-endian: bytes blue, green, red, unused */
	BOOT_FB_XBGR8888 = 2, /* 32-bit 0x00BBGGRR */
};

struct boot_info {
	u64 magic; /* BOOT_INFO_MAGIC */
	u64 kernel_base, kernel_end;
	u32 nregions;
	u32 reserved;
	struct boot_mem_region regions[BOOT_INFO_MAX_REGIONS];
	struct {
		u64 base; /* physical address of the top-left pixel */
		u32 width, height;
		u32 stride; /* bytes per row */
		u32 format; /* enum boot_fb_format */
	} fb;
	u64 acpi_rsdp; /* physical address of the ACPI root pointer, 0 if none */
	/* The GPT partition the loader was read from (its unique partition GUID, as stored in
	 * the table), if boot_part_known: the kernel uses that volume. */
	u8 boot_part_guid[16];
	u32 boot_part_known;
	u32 reserved2;
};

#endif /* !__ASSEMBLY__ */

#endif /* OS001_BOOT_INFO_H */
