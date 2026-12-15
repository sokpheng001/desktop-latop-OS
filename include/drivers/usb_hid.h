/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB HID boot protocol (drivers/usb/hid.c): finding a boot keyboard or mouse in a
 * configuration descriptor, turning boot keyboard reports into key events and decoding
 * boot mouse reports. Free of any host controller, so it is tested on the host
 * (tests/usbhid_test.c).
 */

#ifndef OS001_DRIVERS_USB_HID_H
#define OS001_DRIVERS_USB_HID_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Boot interface protocols (USB HID 1.11, 4.3). */
#define USB_HID_PROTOCOL_KEYBOARD 1u
#define USB_HID_PROTOCOL_MOUSE	  2u

/* A boot keyboard report: modifiers, reserved, six key usages (HID 1.11, B.1). */
#define USB_KBD_REPORT_LEN 8u

/* What the configuration descriptor says about a boot interface and its interrupt IN
 * endpoint (USB 2.0, 9.6.3 to 9.6.6). */
struct usb_hid_iface {
	u8 config_value; /* bConfigurationValue, for SET_CONFIGURATION */
	u8 number;	 /* bInterfaceNumber */
	u8 endpoint;	 /* bEndpointAddress: 0x81 to 0x8f */
	u8 interval;	 /* bInterval, as the device gave it */
	u16 max_packet;	 /* wMaxPacketSize, bits 10:0 */
	u16 report_len;	 /* its report descriptor's length (usb_hid_find_report only) */
};

/*
 * Find the first boot interface with the given protocol (alternate setting 0) and its
 * first interrupt IN endpoint in the configuration descriptor config, len bytes of it
 * read. Untrusted input: every descriptor must lie inside len and inside the length the
 * configuration gives. Returns 0 and fills *out, or -1.
 */
int usb_hid_find_boot(const u8 *config, u32 len, u8 protocol, struct usb_hid_iface *out);

/*
 * Find the first HID interface with no boot protocol (subclass 0, protocol 0; a tablet,
 * which has no boot reports), its first interrupt IN endpoint, and the length of its
 * report descriptor from the HID descriptor that follows the interface (HID 1.11,
 * 6.2.1: the first class descriptor of type Report). Untrusted input, as
 * usb_hid_find_boot. Returns 0 and fills *out (report_len not 0), or -1.
 */
int usb_hid_find_report(const u8 *config, u32 len, struct usb_hid_iface *out);

/*
 * A boot keyboard report of len bytes arrived: compare it with the previous one in state
 * and report every key released, then every key pressed, as key codes of the keyboard
 * layer (include/keyboard.h) through key(). Reports that are too short and "rollover
 * error" reports are ignored, keeping the previous state. state starts as all zeros.
 */
void usb_kbd_report(u8 state[USB_KBD_REPORT_LEN], const u8 *report, u32 len,
		    void (*key)(u32 code, bool pressed));

/* A boot mouse report: buttons, then X and Y movement as signed bytes; more bytes may
 * follow (a wheel, vendor data) and are ignored (HID 1.11, B.2). */
#define USB_MOUSE_REPORT_MIN 3u

struct usb_mouse_move {
	s32 dx, dy;  /* right and down are positive */
	u32 buttons; /* bit 0 left, 1 right, 2 middle */
};

/* Decode a boot mouse report of len bytes into *m. Returns false (and leaves *m alone)
 * for a report too short to be one. Buttons beyond the first three are dropped. */
bool usb_mouse_report(const u8 *report, u32 len, struct usb_mouse_move *m);

/* The keyboard layer's key code for HID keyboard usage u (HID Usage Tables 1.12, 10),
 * or 0 if it has none. */
u32 usb_kbd_code(u8 usage);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_USB_HID_H */
