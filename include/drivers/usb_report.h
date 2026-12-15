/*
 * Project: OS-001
 * Date: 2026-12-15
 * Authors: kwan, oda, sokpheng001
 *
 * USB HID report descriptors (drivers/usb/report.c): finding the absolute X and Y
 * fields and the buttons of a tablet-like pointer (as UTM's and QEMU's USB tablet, which
 * has no boot protocol), and decoding its reports. Free of any host controller, so it
 * is tested on the host (tests/usbhid_test.c).
 */

#ifndef OS001_DRIVERS_USB_REPORT_H
#define OS001_DRIVERS_USB_REPORT_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Longest report descriptor read, and longest report decoded (in bytes). */
#define USB_REPORT_DESC_MAX 1024u
#define USB_REPORT_MAX	    64u

/* Buttons looked for: Button page usages 1 to 3 (left, right, middle). */
#define USB_TABLET_BUTTONS 3u

/* A value in a report: where it lies and the range the device declared for it. */
struct usb_report_field {
	u16 offset; /* first bit, counted from the first data byte (after a report ID) */
	u8 size;    /* bits, 1 to 32 */
	s32 min, max;
};

/* What a tablet's report descriptor says about its input report. */
struct usb_tablet {
	u8 report_id; /* the report's ID, or 0 if the device uses none */
	struct usb_report_field x, y;
	u16 button_offset[USB_TABLET_BUTTONS];
	u8 button_found; /* bit n: button n+1 was found */
	u16 report_bits; /* the report's length, data only */
};

/*
 * Read the report descriptor desc (len bytes, from the device: untrusted) and find an
 * input report holding an absolute X and Y (Generic Desktop usages 0x30 and 0x31) and, if
 * there, buttons 1 to 3. Every item must lie inside len, fields at most 32 bits, reports
 * at most USB_REPORT_MAX bytes, each logical maximum above its minimum, and the global
 * stack (Push, Pop) and collections nested at most a few levels; anything else rejects
 * the whole descriptor. Returns 0 and fills *t, or -1.
 */
int usb_tablet_parse(const u8 *desc, u32 len, struct usb_tablet *t);

/* A tablet report decoded: x and y from 0 to their range, as usb_tablet_report gives. */
struct usb_tablet_pos {
	u32 x, x_range;
	u32 y, y_range;
	u32 buttons; /* bit 0 left, 1 right, 2 middle */
};

/*
 * Decode the input report of len bytes (with its report ID first if t has one) into *p.
 * Values outside the declared range are clamped to it. Returns false for a report with
 * another ID or too short to hold the fields.
 */
bool usb_tablet_report(const struct usb_tablet *t, const u8 *report, u32 len,
		       struct usb_tablet_pos *p);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_USB_REPORT_H */
