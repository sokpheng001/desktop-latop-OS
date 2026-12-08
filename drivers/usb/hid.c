/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB HID boot protocol, from the Device Class Definition for Human Interface Devices
 * (HID) 1.11 (4.2, 4.3, appendix B), the HID Usage Tables 1.12 (10, keyboard page) and
 * the USB 2.0 specification (9.6, standard descriptors). Boot devices need no report
 * descriptor parsing: their reports have a fixed layout. Everything here reads untrusted
 * bytes from a device and checks them before use.
 */

#include "drivers/usb_hid.h"
#include "keyboard.h"

/* Standard descriptors (USB 2.0, 9.4, table 9-5; 9.6.3 to 9.6.6). */
#define DESC_CONFIG	  2u
#define DESC_INTERFACE	  4u
#define DESC_ENDPOINT	  5u
#define CONFIG_LEN	  9u
#define INTERFACE_LEN	  9u
#define ENDPOINT_LEN	  7u
#define EP_DIR_IN	  0x80u
#define EP_NUMBER(a)	  ((a) & 0x0fu)
#define EP_TYPE(attr)	  ((attr) & 3u)
#define EP_INTERRUPT	  3u
#define EP_MAX_PACKET(w)  ((w) & 0x7ffu)
#define CLASS_HID	  3u
#define SUBCLASS_BOOT	  1u
#define KBD_ROLLOVER	  1u /* "ErrorRollOver" in every key slot: too many keys held */
#define KBD_KEYS_OFFSET	  2u
#define KBD_MODIFIER_BITS 8u

/*
 * Key codes for the keyboard usages 0x04 (a) to 0x64 (the extra key next to left Shift
 * on ISO keyboards), in the keyboard layer's numbering (virtio-input / evdev). Usages
 * 0x00 to 0x03 are not keys (none, rollover, POST fail, undefined error).
 */
#define USAGE_FIRST 0x04u
#define USAGE_LAST  0x64u
static const u8 usage_codes[USAGE_LAST - USAGE_FIRST + 1] = {
    /* 0x04 a to 0x1d z */
    30,
    48,
    46,
    32,
    18,
    33,
    34,
    35,
    23,
    36,
    37,
    38,
    50,
    49,
    24,
    25,
    16,
    19,
    31,
    20,
    22,
    47,
    17,
    45,
    21,
    44,
    /* 0x1e 1 to 0x27 0 */
    2,
    3,
    4,
    5,
    6,
    7,
    8,
    9,
    10,
    11,
    /* 0x28 Enter, Escape, Backspace, Tab, Space, - = [ ] \, non-US #, ; ' ` , . / */
    28,
    1,
    14,
    15,
    57,
    12,
    13,
    26,
    27,
    43,
    43,
    39,
    40,
    41,
    51,
    52,
    53,
    /* 0x39 Caps Lock, 0x3a F1 to 0x45 F12 */
    58,
    59,
    60,
    61,
    62,
    63,
    64,
    65,
    66,
    67,
    68,
    87,
    88,
    /* 0x46 Print Screen, Scroll Lock, Pause, Insert, Home, Page Up, Delete, End,
     * Page Down, Right, Left, Down, Up, Num Lock */
    99,
    70,
    119,
    110,
    102,
    104,
    111,
    107,
    109,
    106,
    105,
    108,
    103,
    69,
    /* 0x54 keypad / * - + Enter 1 2 3 4 5 6 7 8 9 0 . */
    98,
    55,
    74,
    78,
    96,
    79,
    80,
    81,
    75,
    76,
    77,
    71,
    72,
    73,
    82,
    83,
    /* 0x64 non-US \ */
    86,
};

/* Modifier byte bits 0 to 7: left Ctrl, Shift, Alt, GUI, then the right ones (HID 1.11,
 * 8.3). */
static const u8 modifier_codes[KBD_MODIFIER_BITS] = {29, 42, 56, 125, 97, 54, 100, 126};

u32 usb_kbd_code(u8 usage)
{
	if (usage < USAGE_FIRST || usage > USAGE_LAST)
		return 0;
	return usage_codes[usage - USAGE_FIRST];
}

int usb_hid_find_boot(const u8 *config, u32 len, u8 protocol, struct usb_hid_iface *out)
{
	if (len < CONFIG_LEN || config[0] < CONFIG_LEN || config[1] != DESC_CONFIG)
		return -1;
	u32 total = (u32)config[2] | (u32)config[3] << 8; /* wTotalLength */

	if (total < len)
		len = total; /* nothing past the configuration's own length */
	bool in_iface = false;

	for (u32 at = config[0]; at + 2 <= len;) {
		u32 dlen = config[at];

		if (dlen < 2 || dlen > len - at)
			return -1; /* would loop forever, or reach past what was read */
		const u8 *d = config + at;

		if (d[1] == DESC_INTERFACE) {
			if (dlen < INTERFACE_LEN)
				return -1;
			/* bAlternateSetting 0, class HID, boot subclass, the protocol asked for */
			in_iface = d[3] == 0 && d[5] == CLASS_HID && d[6] == SUBCLASS_BOOT &&
				   d[7] == protocol;
			if (in_iface)
				out->number = d[2];
		} else if (d[1] == DESC_ENDPOINT && in_iface) {
			if (dlen < ENDPOINT_LEN)
				return -1;
			u16 mps = (u16)(d[4] | d[5] << 8);

			if ((d[2] & EP_DIR_IN) && EP_NUMBER(d[2]) != 0 &&
			    EP_TYPE(d[3]) == EP_INTERRUPT && EP_MAX_PACKET(mps) != 0) {
				out->config_value = config[5];
				out->endpoint = d[2] & (EP_DIR_IN | 0x0fu);
				out->max_packet = EP_MAX_PACKET(mps);
				out->interval = d[6];
				return 0;
			}
		}
		at += dlen;
	}
	return -1;
}

#define KBD_KEYS (USB_KBD_REPORT_LEN - KBD_KEYS_OFFSET)

/* Whether usage is among the first n key slots of keys. */
static bool has_key(const u8 *keys, u32 n, u8 usage)
{
	for (u32 i = 0; i < n; i++)
		if (keys[i] == usage)
			return true;
	return false;
}

/* Report, as pressed or released, every key in from that is not in to; a usage listed
 * twice is reported once. */
static void keys_not_in(const u8 *from, const u8 *to, bool pressed,
			void (*key)(u32 code, bool pressed))
{
	for (u32 i = 0; i < KBD_KEYS; i++) {
		u32 code = usb_kbd_code(from[i]);

		if (code && !has_key(to, KBD_KEYS, from[i]) && !has_key(from, i, from[i]))
			key(code, pressed);
	}
}

/* Report the modifiers whose bit differs between old and new and is set in new
 * (pressed) or in old (released). */
static void modifiers(u8 old, u8 new, bool pressed, void (*key)(u32 code, bool pressed))
{
	u8 changed = (u8)((old ^ new) & (pressed ? new : old));

	for (u32 b = 0; b < KBD_MODIFIER_BITS; b++)
		if (changed & (1u << b))
			key(modifier_codes[b], pressed);
}

void usb_kbd_report(u8 state[USB_KBD_REPORT_LEN], const u8 *report, u32 len,
		    void (*key)(u32 code, bool pressed))
{
	if (len < USB_KBD_REPORT_LEN)
		return;
	const u8 *old = state + KBD_KEYS_OFFSET, *new = report + KBD_KEYS_OFFSET;

	/* Too many keys held: the key slots say nothing (HID 1.11, appendix C). */
	if (has_key(new, KBD_KEYS, KBD_ROLLOVER))
		return;
	keys_not_in(old, new, false, key);
	modifiers(state[0], report[0], false, key);
	modifiers(state[0], report[0], true, key);
	keys_not_in(new, old, true, key);
	for (u32 i = 0; i < USB_KBD_REPORT_LEN; i++)
		state[i] = report[i];
}

#define MOUSE_BUTTONS 0x07u /* left, right, middle; the rest is vendor data */

bool usb_mouse_report(const u8 *report, u32 len, struct usb_mouse_move *m)
{
	if (len < USB_MOUSE_REPORT_MIN)
		return false;
	m->buttons = report[0] & MOUSE_BUTTONS;
	m->dx = (s8)report[1];
	m->dy = (s8)report[2];
	return true;
}
