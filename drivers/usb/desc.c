/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB configuration descriptors, from the USB 2.0 specification (9.4, table 9-5; 9.6.3
 * to 9.6.6): a configuration descriptor followed by interface, endpoint and class
 * descriptors, each starting with its length and type. The bytes come from the device
 * and are checked before use.
 */

#include "drivers/usb.h"

#define DESC_CONFIG	 2u
#define DESC_INTERFACE	 4u
#define DESC_ENDPOINT	 5u
#define CONFIG_LEN	 9u
#define INTERFACE_LEN	 9u
#define ENDPOINT_LEN	 7u
#define EP_DIR_IN	 0x80u
#define EP_ADDRESS_MASK	 0x8fu /* direction and number; bits 6:4 are reserved */
#define EP_NUMBER(a)	 ((a) & 0x0fu)
#define EP_TYPE(attr)	 ((attr) & 3u)
#define EP_BULK		 2u
#define EP_INTERRUPT	 3u
#define EP_MAX_PACKET(w) ((w) & 0x7ffu)

static bool satisfied(const struct usb_iface *i, u32 need)
{
	return (!(need & USB_NEED_INTR_IN) || i->intr_in.address) &&
	       (!(need & USB_NEED_BULK_IN) || i->bulk_in.address) &&
	       (!(need & USB_NEED_BULK_OUT) || i->bulk_out.address);
}

/* Note an endpoint descriptor d in i, if it is the first of its kind. */
static void add_endpoint(struct usb_iface *i, const u8 *d)
{
	u16 mps = EP_MAX_PACKET((u16)(d[4] | d[5] << 8));
	u8 address = d[2] & EP_ADDRESS_MASK;
	bool in = address & EP_DIR_IN;
	struct usb_endpoint *e = NULL;

	if (EP_NUMBER(address) == 0 || mps == 0)
		return;
	if (EP_TYPE(d[3]) == EP_INTERRUPT && in)
		e = &i->intr_in;
	else if (EP_TYPE(d[3]) == EP_BULK)
		e = in ? &i->bulk_in : &i->bulk_out;
	if (e && e->address == 0)
		*e = (struct usb_endpoint){.address = address, .interval = d[6], .max_packet = mps};
}

int usb_find_interface(const u8 *config, u32 len, u8 class, u8 subclass, u8 protocol, u32 need,
		       struct usb_iface *out)
{
	if (len < CONFIG_LEN || config[0] < CONFIG_LEN || config[1] != DESC_CONFIG)
		return -1;
	u32 total = (u32)config[2] | (u32)config[3] << 8; /* wTotalLength */

	if (total < len)
		len = total; /* nothing past the configuration's own length */
	struct usb_iface cur = {0};
	bool in_iface = false;

	for (u32 at = config[0]; at + 2 <= len;) {
		u32 dlen = config[at];

		if (dlen < 2 || dlen > len - at)
			return -1; /* would loop forever, or reach past what was read */
		const u8 *d = config + at;

		if (d[1] == DESC_INTERFACE) {
			if (dlen < INTERFACE_LEN)
				return -1;
			/* bAlternateSetting 0 and the class, subclass and protocol asked for */
			in_iface =
			    d[3] == 0 && d[5] == class && d[6] == subclass && d[7] == protocol;
			cur = (struct usb_iface){.config_value = config[5], .number = d[2]};
		} else if (d[1] == DESC_ENDPOINT && in_iface) {
			if (dlen < ENDPOINT_LEN)
				return -1;
			add_endpoint(&cur, d);
			if (satisfied(&cur, need)) {
				*out = cur;
				return 0;
			}
		}
		at += dlen;
	}
	return -1;
}
