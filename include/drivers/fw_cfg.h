/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * QEMU firmware configuration device (fw_cfg), MMIO interface with DMA, as described
 * in QEMU's "QEMU Firmware Configuration (fw_cfg) Device" specification
 * (docs/specs/fw_cfg.rst). Used to find and write named configuration files.
 */

#ifndef OS001_DRIVERS_FW_CFG_H
#define OS001_DRIVERS_FW_CFG_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Longest file name in the file directory, including the terminating NUL. */
#define FW_CFG_NAME_SIZE 56u

struct fw_cfg {
	uptr base; /* MMIO registers */
};

/*
 * Check for a fw_cfg device at base with the DMA interface (needed for writes).
 * Returns false if the signature or the DMA feature is missing.
 */
bool fw_cfg_probe(struct fw_cfg *fw, uptr base);

/*
 * Look up name in the file directory. Returns true and sets *select (the item's key)
 * and *size (bytes), or false if there is no such file.
 */
bool fw_cfg_find(struct fw_cfg *fw, const char *name, u16 *select, u32 *size);

/*
 * Write len bytes of buf to item select by DMA. buf must be a kernel address the
 * device can reach (any kernel address: the kernel's map is an identity map).
 * Returns false if the device reports an error or does not finish.
 */
bool fw_cfg_write(struct fw_cfg *fw, u16 select, const void *buf, u32 len);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_FW_CFG_H */
