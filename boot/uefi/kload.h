/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * What the UEFI loaders for every architecture share (boot/uefi/kload.c): reading the
 * kernel and its signature from the boot disk, checking the signature, and loading the
 * kernel's ELF segments at their physical addresses. Each loader provides the two
 * functions below for its own machine.
 */

#ifndef WYRM_BOOT_KLOAD_H
#define WYRM_BOOT_KLOAD_H

#include "boot_info.h"
#include "efi.h"

/* Where the kernel is, on the disk the loader came from (UCS-2, '\' separated). */
#define KERNEL_PATH	  u"\\WYRM\\KERNEL.ELF"
#define KERNEL_PATH_ASCII "\\WYRM\\KERNEL.ELF"
#define SIG_PATH	  u"\\WYRM\\KERNEL.SIG"
#define SIG_PATH_ASCII	  "\\WYRM\\KERNEL.SIG"

/* ELF machine numbers (System V ABI): the kernel must be built for the loader's CPU. */
#define ELF_MACHINE_X86_64  62u
#define ELF_MACHINE_AARCH64 183u

/* Provided by each loader: print on its console(s), while the firmware still runs. */
void loader_puts(const char *s);

/* Provided by each loader: stop for good after the reason was printed ("Loader: why,
 * halting"), telling the user on the screen too where the loader can. */
void loader_halt(struct efi_system_table *st, const char *why) __attribute__((noreturn));

void loader_put_dec(u64 v);
void loader_put_hex(u64 v);

/* Print "Loader: why, halting", stop the firmware's watchdog and halt. */
void loader_fail(struct efi_system_table *st, const char *why) __attribute__((noreturn));

/*
 * Read \WYRM\KERNEL.ELF and \WYRM\KERNEL.SIG from the loader's own disk and check the
 * signature over the whole file before any of it is parsed; stops on any failure.
 * Returns the file's size and its contents in *out.
 */
u64 kload_read_kernel(efi_handle image, struct efi_system_table *st, u8 **out);

/*
 * Check the ELF headers (a 64-bit little-endian executable for machine), take the pages
 * covering every loadable segment from the firmware at exactly their physical addresses
 * and copy the segments there; stops on any failure. Returns the entry point and the
 * page-aligned range [*lo, *hi) the kernel occupies, and prints both.
 */
u64 kload_elf(struct efi_system_table *st, const u8 *file, u64 size, u16 machine, u64 *lo, u64 *hi);

/*
 * Turn the final memory map (map_size bytes of desc_size-byte descriptors, as
 * GetMemoryMap returned them) into bi's regions, merging neighbours of one type.
 */
void kload_regions(struct boot_info *bi, const u8 *map, u64 map_size, u64 desc_size);

/* A partition GUID's size in bytes (UEFI 2.10, appendix A). */
#define GPT_GUID_BYTES 16u

/*
 * Find the GPT partition the loader was read from (its device path's hard drive node)
 * and hand its unique GUID to the kernel in bi (boot_part_guid, boot_part_known), so
 * the kernel mounts the same volume; prints it, or that it is not known.
 */
void kload_find_boot_partition(efi_handle image, struct efi_system_table *st, struct boot_info *bi);

/*
 * The screen into bi->fb, if it has a linear 32-bit framebuffer (otherwise bi->fb.format
 * is BOOT_FB_NONE): first switched to the display's own size when the firmware knows it
 * (EDID) and offers that mode, else as the firmware set it up.
 */
void kload_find_screen(struct efi_system_table *st, struct boot_info *bi);

#endif /* WYRM_BOOT_KLOAD_H */
