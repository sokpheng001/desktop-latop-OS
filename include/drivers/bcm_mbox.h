/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Broadcom VideoCore mailbox (BCM2711): messages to the GPU firmware through the
 * property interface, as documented in the Raspberry Pi firmware wiki ("Mailboxes",
 * "Mailbox property interface"). Used for the framebuffer.
 */

#ifndef OS001_DRIVERS_BCM_MBOX_H
#define OS001_DRIVERS_BCM_MBOX_H

#include "fb.h"
#include "types.h"

#ifndef __ASSEMBLY__

struct bcm_mbox {
	uptr base; /* mailbox registers (ARM view) */
};

/*
 * Send the property message in buf (16-byte aligned, in the first gigabyte of RAM,
 * its size in bytes in buf[0]) on the ARM-to-VideoCore property channel and wait for
 * the firmware's answer, written back into buf. Returns false if the mailbox does not
 * answer or the firmware reports the message as failed.
 */
bool bcm_mbox_property(const struct bcm_mbox *mb, u32 *buf);

/*
 * Ask the firmware for a width x height framebuffer, 32 bits per pixel, 0x00RRGGBB
 * pixels. On success *out describes it (base is the ARM physical address) and *size
 * is its length in bytes. Returns false if the firmware refuses or offers anything
 * else (another depth or pixel order).
 */
bool bcm_mbox_framebuffer(const struct bcm_mbox *mb, u32 width, u32 height, struct fb *out,
			  usize *size);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_BCM_MBOX_H */
