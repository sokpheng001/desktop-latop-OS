/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * QEMU ramfb: a display whose framebuffer is ordinary guest RAM, set up by writing
 * its address and mode to the fw_cfg file "etc/ramfb" (QEMU -device ramfb).
 */

#ifndef OS001_DRIVERS_RAMFB_H
#define OS001_DRIVERS_RAMFB_H

#include "drivers/fw_cfg.h"
#include "fb.h"
#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Allocate a width x height XRGB8888 framebuffer and hand it to the display. On success
 * *out describes it (its pixels are zero, black) and true is returned; false if QEMU
 * has no ramfb device, there is not enough contiguous memory, or the write fails.
 */
bool ramfb_init(struct fw_cfg *fw, u32 width, u32 height, struct fb *out);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_RAMFB_H */
