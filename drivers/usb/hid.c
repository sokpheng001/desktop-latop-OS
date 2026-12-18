/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB HID boot protocol, from the Device Class Definition for Human Interface Devices
 * (HID) 1.11 (4.2, 4.3, appendix B) and the HID Usage Tables 1.12 (10, keyboard page);
 * descriptors are searched by drivers/usb/desc.c. Boot devices need no report
 * descriptor parsing: their reports have a fixed layout. Everything here reads untrusted
 * bytes from a device and checks them before use.
 */

#include "drivers/usb.h"
#include "drivers/usb_hid.h"
#include "keyboard.h"

/* The HID class and boot subclass (HID 1.11, 4.1, 4.2), and boot keyboard reports. */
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
	struct usb_iface i;

	if (usb_find_interface(config, len, CLASS_HID, SUBCLASS_BOOT, protocol, USB_NEED_INTR_IN,
			       &i) != 0)
		return -1;
	*out = (struct usb_hid_iface){.config_value = i.config_value,
				      .number = i.number,
				      .endpoint = i.intr_in.address,
				      .interval = i.intr_in.interval,
				      .max_packet = i.intr_in.max_packet};
	return 0;
}

/* Descriptor types (USB 2.0, table 9-5; HID 1.11, 7.1) and the HID descriptor's layout
 * (6.2.1): length, type, bcdHID, country, number of class descriptors, then for each
 * its type and length. */
#define DESC_INTERFACE 4u
#define DESC_HID       0x21u
#define DESC_REPORT    0x22u
#define HID_DESC_MIN   9u
#define HID_DESC_NUM   5u
#define HID_DESC_LIST  6u
#define HID_DESC_ENTRY 3u
#define SUBCLASS_NONE  0u
#define PROTOCOL_NONE  0u

/* The report descriptor length in the HID descriptor right after interface number's
 * descriptor (alternate setting 0), or 0. Bounds checked as usb_find_interface does. */
static u16 report_length(const u8 *config, u32 len, u8 number)
{
	u32 total = (u32)config[2] | (u32)config[3] << 8;
	bool in_iface = false;

	if (total < len)
		len = total;
	for (u32 at = config[0]; at + 2 <= len;) {
		u32 dlen = config[at];
		const u8 *d = config + at;

		if (dlen < 2 || dlen > len - at)
			return 0;
		if (d[1] == DESC_INTERFACE)
			in_iface = dlen > 3 && d[2] == number && d[3] == 0;
		else if (d[1] == DESC_HID && in_iface && dlen >= HID_DESC_MIN) {
			u32 n = d[HID_DESC_NUM];

			for (u32 k = 0; k < n && HID_DESC_LIST + HID_DESC_ENTRY * (k + 1) <= dlen;
			     k++) {
				const u8 *e = d + HID_DESC_LIST + HID_DESC_ENTRY * k;

				if (e[0] == DESC_REPORT)
					return (u16)(e[1] | e[2] << 8);
			}
			return 0;
		}
		at += dlen;
	}
	return 0;
}

int usb_hid_find_report(const u8 *config, u32 len, struct usb_hid_iface *out)
{
	struct usb_iface i;

	if (usb_find_interface(config, len, CLASS_HID, SUBCLASS_NONE, PROTOCOL_NONE,
			       USB_NEED_INTR_IN, &i) != 0)
		return -1;
	u16 rlen = report_length(config, len, i.number);

	if (rlen == 0)
		return -1;
	*out = (struct usb_hid_iface){.config_value = i.config_value,
				      .number = i.number,
				      .endpoint = i.intr_in.address,
				      .interval = i.intr_in.interval,
				      .max_packet = i.intr_in.max_packet,
				      .report_len = rlen};
	return 0;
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
