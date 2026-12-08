/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB descriptors shared by the class drivers (drivers/usb/desc.c): finding an interface
 * and its endpoints in a configuration descriptor. Free of any host controller, so it is
 * tested on the host (tests/usbhid_test.c, tests/usbmsc_test.c).
 */

#ifndef OS001_DRIVERS_USB_H
#define OS001_DRIVERS_USB_H

#include "types.h"

#ifndef __ASSEMBLY__

/* An endpoint of an interface (USB 2.0, 9.6.6); address 0 means none. */
struct usb_endpoint {
	u8 address;	/* bEndpointAddress: number in bits 3:0, bit 7 set for IN */
	u8 interval;	/* bInterval, as the device gave it */
	u16 max_packet; /* wMaxPacketSize, bits 10:0 */
};

/* An interface (alternate setting 0) and the first endpoint of each kind it has. */
struct usb_iface {
	u8 config_value; /* bConfigurationValue, for SET_CONFIGURATION */
	u8 number;	 /* bInterfaceNumber */
	struct usb_endpoint intr_in, bulk_in, bulk_out;
};

/* Endpoints an interface must have to be chosen. */
#define USB_NEED_INTR_IN  (1u << 0)
#define USB_NEED_BULK_IN  (1u << 1)
#define USB_NEED_BULK_OUT (1u << 2)

/*
 * Find the first interface (alternate setting 0) of the given class, subclass and
 * protocol that has every endpoint in need, in the configuration descriptor config, len
 * bytes of it read. Untrusted input: every descriptor must lie inside len and inside the
 * length the configuration gives; endpoint 0 and endpoints of packet size 0 are skipped.
 * Returns 0 and fills *out, or -1.
 */
int usb_find_interface(const u8 *config, u32 len, u8 class, u8 subclass, u8 protocol, u32 need,
		       struct usb_iface *out);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_USB_H */
