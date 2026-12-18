/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the USB HID boot protocol code (drivers/usb/hid.c) and the pointer layer
 * (kernel/pointer.c): the usage table, keyboard reports turned into presses and
 * releases, mouse reports, the pointer kept inside the screen, and the search for a boot
 * interface in configuration descriptors, including damaged and hostile ones that must
 * be rejected without reading past what the device sent; and tablet report descriptors
 * (drivers/usb/report.c) and their reports, also damaged and hostile ones.
 */

#include "drivers/usb_hid.h"
#include "drivers/usb_report.h"
#include "keyboard.h"
#include "pointer.h"

int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("usbhid_test: FAILED: %s\n", what);
		failures++;
	}
}

/* Key events recorded by the report decoder, as code * 2 + pressed. */
#define EVENTS_MAX 64
static u32 events[EVENTS_MAX];
static u32 event_count;

static void record(u32 code, bool pressed)
{
	if (event_count < EVENTS_MAX)
		events[event_count] = code * 2 + (pressed ? 1 : 0);
	event_count++;
}

#define PRESS(c)   ((c) * 2 + 1)
#define RELEASE(c) ((c) * 2)

/* Feed one report and compare the events with want (n of them). */
static void report(u8 *state, const u8 *r, u32 len, const u32 *want, u32 n, const char *what)
{
	event_count = 0;
	usb_kbd_report(state, r, len, record);
	bool ok = event_count == n;

	for (u32 i = 0; ok && i < n; i++)
		ok = events[i] == want[i];
	check(ok, what);
}

static void test_usages(void)
{
	check(usb_kbd_code(0x04) == KEY_A, "usage 0x04 is A");
	check(usb_kbd_code(0x1d) == 44, "usage 0x1d is Z");
	check(usb_kbd_code(0x1e) == KEY_1, "usage 0x1e is 1");
	check(usb_kbd_code(0x27) == 11, "usage 0x27 is 0");
	check(usb_kbd_code(0x28) == KEY_ENTER, "usage 0x28 is Enter");
	check(usb_kbd_code(0x29) == KEY_ESC, "usage 0x29 is Escape");
	check(usb_kbd_code(0x2a) == KEY_BACKSPACE, "usage 0x2a is Backspace");
	check(usb_kbd_code(0x2b) == KEY_TAB, "usage 0x2b is Tab");
	check(usb_kbd_code(0x2c) == KEY_SPACE, "usage 0x2c is Space");
	check(usb_kbd_code(0x38) == 53, "usage 0x38 is /");
	check(usb_kbd_code(0x39) == KEY_CAPSLOCK, "usage 0x39 is Caps Lock");
	check(usb_kbd_code(0x45) == 88, "usage 0x45 is F12");
	check(usb_kbd_code(0x52) == 103, "usage 0x52 is Up");
	check(usb_kbd_code(0x64) == 86, "usage 0x64 is the ISO key");
	const u8 none[] = {0x00, 0x01, 0x02, 0x03, 0x65, 0x80, 0xe0, 0xff};

	for (u32 i = 0; i < sizeof(none); i++)
		check(usb_kbd_code(none[i]) == 0, "non-key usages have no key code");
}

static void test_reports(void)
{
	u8 state[USB_KBD_REPORT_LEN] = {0};
	const u8 a[8] = {0, 0, 0x04}, empty[8] = {0};
	const u8 shift_h[8] = {0x02, 0, 0x0b}, shift[8] = {0x02};
	const u8 ab[8] = {0, 0, 0x04, 0x05}, b[8] = {0, 0, 0, 0, 0, 0, 0, 0x05};
	const u8 rollover[8] = {0x01, 0, 1, 1, 1, 1, 1, 1};
	const u8 dup[8] = {0, 0, 0x06, 0x06, 0, 0x06}, junk[8] = {0, 0xff, 0x00, 0x03, 0xe0, 0x65};
	const u8 rshift_alt[8] = {0x60, 0, 0}; /* right Shift, right Alt */

	report(state, a, 8, (const u32[]){PRESS(KEY_A)}, 1, "pressing A");
	report(state, a, 8, NULL, 0, "a key held is not reported again");
	report(state, empty, 8, (const u32[]){RELEASE(KEY_A)}, 1, "releasing A");
	report(state, shift_h, 8, (const u32[]){PRESS(KEY_LEFTSHIFT), PRESS(35)}, 2,
	       "Shift is pressed before H");
	report(state, shift, 8, (const u32[]){RELEASE(35)}, 1, "H released, Shift held");
	report(state, empty, 8, (const u32[]){RELEASE(KEY_LEFTSHIFT)}, 1, "Shift released");
	report(state, shift_h, 8, (const u32[]){PRESS(KEY_LEFTSHIFT), PRESS(35)}, 2, "Shift-H");
	report(state, empty, 8, (const u32[]){RELEASE(35), RELEASE(KEY_LEFTSHIFT)}, 2,
	       "H is released before Shift");
	report(state, ab, 8, (const u32[]){PRESS(KEY_A), PRESS(48)}, 2, "two keys at once");
	report(state, b, 8, (const u32[]){RELEASE(KEY_A)}, 1, "a key moving slots is held");
	report(state, rollover, 8, NULL, 0, "a rollover report is ignored");
	report(state, b, 4, NULL, 0, "a short report is ignored");
	report(state, rollover, 7, NULL, 0, "a 7-byte report is ignored");
	report(state, empty, 8, (const u32[]){RELEASE(48)}, 1,
	       "the state from before the ignored reports is kept");
	report(state, dup, 8, (const u32[]){PRESS(46)}, 1, "a key listed three times, once");
	report(state, empty, 8, (const u32[]){RELEASE(46)}, 1, "and released once");
	report(state, junk, 8, NULL, 0, "usages that are not keys are ignored");
	report(state, empty, 8, NULL, 0, "nothing to release after them");
	report(state, rshift_alt, 8, (const u32[]){PRESS(KEY_RIGHTSHIFT), PRESS(100)}, 2,
	       "right Shift and right Alt");
	const u8 all[8] = {0xff};

	report(state, all, 8,
	       (const u32[]){PRESS(KEY_LEFTCTRL), PRESS(KEY_LEFTSHIFT), PRESS(KEY_LEFTALT),
			     PRESS(125), PRESS(KEY_RIGHTCTRL), PRESS(126)},
	       6, "every modifier");
	u8 longer[12] = {0, 0, 0x04, 0, 0, 0, 0, 0, 0x05, 0x06, 0x07, 0x08};

	report(state, longer, 12,
	       (const u32[]){RELEASE(KEY_LEFTCTRL), RELEASE(KEY_LEFTSHIFT), RELEASE(KEY_LEFTALT),
			     RELEASE(125), RELEASE(KEY_RIGHTCTRL), RELEASE(KEY_RIGHTSHIFT),
			     RELEASE(100), RELEASE(126), PRESS(KEY_A)},
	       9, "bytes past the boot report are not keys");
}

/* A configuration like a boot keyboard's: configuration, interface, HID descriptor,
 * interrupt IN endpoint 1 of 8 bytes every 10 ms. */
static const u8 keyboard_config[] = {
    9, 2,    34,   0, 1, 1, 0,	  0xa0, 50, /* configuration 1, 34 bytes */
    9, 4,    0,	   0, 1, 3, 1,	  1,	0,  /* interface 0: HID, boot, keyboard */
    9, 0x21, 0x11, 1, 0, 1, 0x22, 63,	0,  /* HID descriptor */
    7, 5,    0x81, 3, 8, 0, 10,		    /* endpoint 0x81, interrupt, 8 bytes, 10 ms */
};
#define CONFIG_SIZE sizeof(keyboard_config)
#define IFACE_AT    9u
#define EP_AT	    27u

/*
 * The buffer handed to the parser: the configuration, then what a parser reading too far
 * would find: another valid boot keyboard interface and endpoint. A parser that stays
 * inside the length it was given never finds the second one.
 */
static u8 buffer[128];

static u32 load(const u8 *config, u32 n)
{
	static const u8 bait[] = {9, 4, 5, 0, 1, 3, 1, 1, 0, 7, 5, 0x82, 3, 8, 0, 1};

	for (u32 i = 0; i < sizeof(buffer); i++)
		buffer[i] = bait[i % sizeof(bait)];
	for (u32 i = 0; i < n; i++)
		buffer[i] = config[i];
	return n;
}

static int find(const u8 *config, u32 n, u8 protocol, struct usb_hid_iface *out)
{
	return usb_hid_find_boot(buffer, load(config, n), protocol, out);
}

/* Find in the standard configuration with byte at changed to v. */
static int find_changed(u32 at, u8 v)
{
	u8 c[CONFIG_SIZE];
	struct usb_hid_iface f;

	for (u32 i = 0; i < CONFIG_SIZE; i++)
		c[i] = keyboard_config[i];
	c[at] = v;
	return find(c, CONFIG_SIZE, USB_HID_PROTOCOL_KEYBOARD, &f);
}

static void test_find(void)
{
	struct usb_hid_iface f = {0};

	check(find(keyboard_config, CONFIG_SIZE, USB_HID_PROTOCOL_KEYBOARD, &f) == 0 &&
		  f.config_value == 1 && f.number == 0 && f.endpoint == 0x81 && f.max_packet == 8 &&
		  f.interval == 10,
	      "a boot keyboard is found with its endpoint");
	check(find(keyboard_config, CONFIG_SIZE, USB_HID_PROTOCOL_MOUSE, &f) != 0,
	      "a keyboard is not a mouse");

	/* Every shorter read must fail: the endpoint is the last descriptor. */
	bool all = true;

	for (u32 n = 0; n < CONFIG_SIZE; n++)
		all &= find(keyboard_config, n, USB_HID_PROTOCOL_KEYBOARD, &f) != 0;
	check(all, "no truncated configuration is accepted");

	check(find_changed(2, 33) != 0, "wTotalLength cutting the endpoint short");
	check(find_changed(2, 200) == 0, "wTotalLength longer than the read is cut to it");
	check(find_changed(3, 0xff) == 0, "a huge wTotalLength is cut to the read");
	check(find_changed(1, 1) != 0, "not a configuration descriptor");
	check(find_changed(0, 8) != 0, "a configuration descriptor that is too short");
	check(find_changed(IFACE_AT, 0) != 0, "a descriptor of length 0");
	check(find_changed(IFACE_AT, 1) != 0, "a descriptor of length 1");
	check(find_changed(IFACE_AT, 8) != 0, "an interface descriptor that is too short");
	check(find_changed(IFACE_AT, 200) != 0, "a descriptor longer than the configuration");
	check(find_changed(EP_AT, 6) != 0, "an endpoint descriptor that is too short");
	check(find_changed(EP_AT, 8) != 0, "an endpoint reaching past the configuration");
	check(find_changed(IFACE_AT + 3, 1) != 0, "an alternate setting");
	check(find_changed(IFACE_AT + 5, 8) != 0, "not a HID interface");
	check(find_changed(IFACE_AT + 6, 0) != 0, "not a boot interface");
	check(find_changed(EP_AT + 2, 0x01) != 0, "an OUT endpoint");
	check(find_changed(EP_AT + 2, 0x80) != 0, "endpoint 0");
	check(find_changed(EP_AT + 3, 2) != 0, "a bulk endpoint");
	check(find_changed(EP_AT + 4, 0) != 0, "a packet size of 0");
	check(find_changed(EP_AT + 2, 0xf3) == 0, "reserved address bits are tolerated");
	u8 c[CONFIG_SIZE];
	struct usb_hid_iface g;

	for (u32 i = 0; i < CONFIG_SIZE; i++)
		c[i] = keyboard_config[i];
	c[EP_AT + 2] = 0xf3;
	check(find(c, CONFIG_SIZE, USB_HID_PROTOCOL_KEYBOARD, &g) == 0 && g.endpoint == 0x83,
	      "and cleared from the endpoint address");
	c[EP_AT + 2] = 0x81;
	c[EP_AT + 5] = 0xf8; /* additional transactions bits above the size */
	check(find(c, CONFIG_SIZE, USB_HID_PROTOCOL_KEYBOARD, &g) == 0 && g.max_packet == 8,
	      "wMaxPacketSize keeps bits 10:0");

	/* Descriptors one byte short, with everything after them moved up to match (so only
	 * the length check can refuse them). */
	static const u8 short_iface[] = {
	    9, 2,    33,   0, 1, 1, 0,	  0xa0, 50, 8, 4, 0,	0, 1, 3, 1,  1,
	    9, 0x21, 0x11, 1, 0, 1, 0x22, 63,	0,  7, 5, 0x81, 3, 8, 0, 10,
	};
	static const u8 short_config[] = {
	    8, 2,    33,   0, 1, 1, 0,	  0xa0, 9, 4, 0, 0,    1, 3, 1, 1,  0,
	    9, 0x21, 0x11, 1, 0, 1, 0x22, 63,	0, 7, 5, 0x81, 3, 8, 0, 10,
	};

	check(find(short_iface, sizeof(short_iface), USB_HID_PROTOCOL_KEYBOARD, &g) != 0,
	      "an 8-byte interface descriptor");
	check(find(short_config, sizeof(short_config), USB_HID_PROTOCOL_KEYBOARD, &g) != 0,
	      "an 8-byte configuration descriptor");

	/* Every value in every byte: the parser must never report an endpoint that is not
	 * an interrupt IN endpoint of a boot keyboard inside the configuration. */
	bool sane = true;

	for (u32 at = 0; at < CONFIG_SIZE; at++)
		for (u32 v = 0; v < 256; v++) {
			for (u32 i = 0; i < CONFIG_SIZE; i++)
				c[i] = keyboard_config[i];
			c[at] = (u8)v;
			if (find(c, CONFIG_SIZE, USB_HID_PROTOCOL_KEYBOARD, &g) == 0)
				sane &= (g.endpoint & 0x80) && (g.endpoint & 0x0f) &&
					!(g.endpoint == 0x82 && g.number == 5) && g.max_packet;
		}
	check(sane, "no changed byte makes the parser report a bad endpoint");
}

static void test_mouse(void)
{
	struct usb_mouse_move m = {.dx = 5, .dy = 6, .buttons = 7};
	const u8 r[] = {0xf9, 0x80, 0x7f, 0x01, 0x02};

	check(!usb_mouse_report(r, 2, &m) && m.dx == 5 && m.dy == 6 && m.buttons == 7,
	      "a 2-byte mouse report is ignored and changes nothing");
	check(usb_mouse_report(r, 3, &m) && m.buttons == 1 && m.dx == -128 && m.dy == 127,
	      "mouse movement is signed; vendor button bits dropped");
	check(usb_mouse_report(r, 5, &m) && m.buttons == 1 && m.dx == -128 && m.dy == 127,
	      "bytes after the boot report are ignored");
}

static bool at(u32 x, u32 y, u32 buttons, u32 presses)
{
	struct pointer_state s;

	pointer_get(&s);
	return s.x == x && s.y == y && s.buttons == buttons && s.presses == presses;
}

static void test_pointer(void)
{
	pointer_init(100, 50);
	check(at(50, 25, 0, 0), "the pointer starts in the middle");
	pointer_event(10, -5, 0);
	check(at(60, 20, 0, 0), "a move");
	pointer_event(-1000, 1000, 0);
	check(at(0, 49, 0, 0), "moves stop at the left and bottom edges");
	pointer_event(1000, -1000, 0);
	check(at(99, 0, 0, 0), "and at the right and top edges");
	pointer_event(-2147483647 - 1, 2147483647, 0);
	check(at(0, 49, 0, 0), "the largest moves do not overflow");
	pointer_event(0, 0, 0xff);
	check(at(0, 49, POINTER_BUTTONS, 3), "three buttons pressed, unknown bits dropped");
	pointer_event(0, 0, POINTER_BUTTONS);
	check(at(0, 49, POINTER_BUTTONS, 3), "buttons held are not pressed again");
	pointer_event(0, 0, POINTER_RIGHT);
	pointer_event(0, 0, POINTER_LEFT | POINTER_RIGHT);
	check(at(0, 49, POINTER_LEFT | POINTER_RIGHT, 4), "released and pressed again: one more");
	pointer_init(0, 0);
	pointer_event(5, 5, 0);
	check(at(0, 0, 0, 0), "a screen of no size keeps the pointer at 0,0");
	pointer_init(100000, 3);
	check(at(POINTER_MAX_SIDE / 2, 1, 0, 0), "a huge screen is cut to the largest side");
	pointer_event(2147483647, 0, 0);
	check(at(POINTER_MAX_SIDE - 1, 1, 0, 0), "and the pointer stays inside it");
}

/*
 * A tablet's report descriptor, written here from HID 1.11 6.2.2 item by item: Usage
 * Page (Generic Desktop), Usage (Mouse), Collection (Application), Usage (Pointer),
 * Collection (Physical); 3 buttons of 1 bit (Button page, usages 1-3, 0 to 1), Input
 * (Data, Variable, Absolute); 5 bits of padding, Input (Constant); X and Y of 16 bits,
 * 0 to 32767, Input (Data, Variable, Absolute); a wheel of 8 bits, -127 to 127, Input
 * (Data, Variable, Relative); End Collection twice.
 */
static const u8 tablet_desc[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00,		    /* collections */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,		    /* buttons 1-3, 0..1 */
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02,					    /* 3 x 1 bit, input */
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,					    /* 5 bits padding */
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x7f,	    /* X, Y 0..32767 */
    0x75, 0x10, 0x95, 0x02, 0x81, 0x02,					    /* 2 x 16 bits */
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, /* wheel */
    0xc0, 0xc0,
};

/* The same with report ID 2 before the buttons, and a Push and Pop around the wheel. */
static const u8 tablet_id_desc[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00,
    0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0xa4,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xb4, 0xc0,
};

/* A relative boot-style mouse: X and Y relative, so not a tablet. */
static const u8 mouse_desc[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25,
    0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0,
};

static u8 copy[sizeof(tablet_desc)];

static int parse_changed(u32 at, u8 v)
{
	struct usb_tablet t;

	for (u32 i = 0; i < sizeof(tablet_desc); i++)
		copy[i] = tablet_desc[i];
	copy[at] = v;
	return usb_tablet_parse(copy, sizeof(copy), &t);
}

static void test_tablet(void)
{
	struct usb_tablet t;
	struct usb_tablet_pos p;

	check(usb_tablet_parse(tablet_desc, sizeof(tablet_desc), &t) == 0, "tablet parsed");
	check(t.report_id == 0 && t.report_bits == 48, "no report ID, 6-byte report");
	check(t.x.offset == 8 && t.x.size == 16 && t.x.min == 0 && t.x.max == 32767,
	      "X at bit 8, 16 bits, 0 to 32767");
	check(t.y.offset == 24 && t.y.size == 16, "Y at bit 24");
	check(t.button_found == 7 && t.button_offset[0] == 0 && t.button_offset[2] == 2,
	      "three buttons at bits 0-2");

	const u8 mid[] = {0x05, 0x00, 0x40, 0xff, 0x7f, 0x00};

	check(usb_tablet_report(&t, mid, sizeof(mid), &p) && p.x == 16384 && p.x_range == 32767 &&
		  p.y == 32767 && p.buttons == 5,
	      "report: x in the middle, y at the bottom, left and middle held");
	const u8 over[] = {0x00, 0xff, 0xff, 0x00, 0x00, 0x00};

	check(usb_tablet_report(&t, over, sizeof(over), &p) && p.x == 32767 && p.y == 0,
	      "a value past the maximum is clamped");
	check(!usb_tablet_report(&t, mid, 4, &p), "a report too short for Y is refused");

	check(usb_tablet_parse(tablet_id_desc, sizeof(tablet_id_desc), &t) == 0 &&
		  t.report_id == 2 && t.x.offset == 8 && t.button_found == 7,
	      "tablet with report ID 2 and Push/Pop parsed");
	const u8 id2[] = {0x02, 0x02, 0xff, 0x7f, 0x00, 0x00, 0x00};
	const u8 id3[] = {0x03, 0x02, 0xff, 0x7f, 0x00, 0x00, 0x00};

	check(usb_tablet_report(&t, id2, sizeof(id2), &p) && p.x == 32767 && p.buttons == 2,
	      "report with ID 2: x at the right, right button");
	check(!usb_tablet_report(&t, id3, sizeof(id3), &p), "a report with another ID is refused");

	/* Not tablets, or hostile. */
	check(usb_tablet_parse(mouse_desc, sizeof(mouse_desc), &t) < 0,
	      "a relative mouse is not a tablet");
	check(usb_tablet_parse(tablet_desc, sizeof(tablet_desc) - 1, &t) < 0,
	      "a missing End Collection is refused");
	check(usb_tablet_parse(tablet_desc, 40, &t) < 0,
	      "a descriptor cut inside an item is refused");
	check(parse_changed(23, 0x21) < 0, "a 33-bit field is refused");
	check(parse_changed(58, 0xff) < 0, "255 fields of 8 bits (a report too long) is refused");
	check(parse_changed(42, 0x80) < 0 && parse_changed(54, 0x00) == 0,
	      "X's maximum below its minimum is refused, a wheel of -127 to 0 is not");
	check(parse_changed(0, 0xb4) < 0, "a Pop without a Push is refused");
	u8 extra[sizeof(tablet_desc) + 1];

	for (u32 i = 0; i < sizeof(tablet_desc); i++)
		extra[i] = tablet_desc[i];
	extra[sizeof(tablet_desc)] = 0xc0;
	check(usb_tablet_parse(extra, sizeof(extra), &t) < 0,
	      "an End Collection too many is refused");

	/* A last item (Logical Maximum, 2 data bytes) whose data lies past the given length:
	 * the bytes after it in memory must not be read as its data. */
	u8 cut[sizeof(tablet_desc) + 3];

	for (u32 i = 0; i < sizeof(tablet_desc); i++)
		cut[i] = tablet_desc[i];
	cut[sizeof(tablet_desc)] = 0x26;
	cut[sizeof(tablet_desc) + 1] = 0x01;
	cut[sizeof(tablet_desc) + 2] = 0x00;
	check(usb_tablet_parse(cut, sizeof(tablet_desc) + 3, &t) == 0 &&
		  usb_tablet_parse(cut, sizeof(tablet_desc) + 1, &t) < 0,
	      "an item whose data reaches past the descriptor is refused");
	check(parse_changed(61, 0xfe) < 0, "a long item reaching past the end is refused");
	check(usb_tablet_parse(tablet_desc, 0, &t) < 0 &&
		  usb_tablet_parse(tablet_desc, USB_REPORT_DESC_MAX + 1, &t) < 0,
	      "empty and oversized descriptors are refused");

	u8 deep[2 * 9 + 9];
	u32 n = 0;

	for (u32 i = 0; i < 9; i++) {
		deep[n++] = 0xa1;
		deep[n++] = 0x00;
	}
	for (u32 i = 0; i < 9; i++)
		deep[n++] = 0xc0;
	check(usb_tablet_parse(deep, n, &t) < 0, "collections nested 9 deep are refused");
}

/* A tablet's configuration (USB 2.0 9.6.3-9.6.6, HID 1.11 6.2.1): configuration 1, one
 * HID interface with no boot protocol, its HID descriptor naming a 74-byte report
 * descriptor, and an interrupt IN endpoint 0x81 of 8 bytes, interval 10. */
static const u8 tablet_config[] = {
    9, 2,    34,   0,	 1, 1, 0,    0xa0, 50, /* configuration, 34 bytes in all */
    9, 4,    0,	   0,	 1, 3, 0,    0,	   0,  /* interface 0: HID, subclass 0, protocol 0 */
    9, 0x21, 0x01, 0x01, 0, 1, 0x22, 74,   0,  /* HID: one Report descriptor of 74 bytes */
    7, 5,    0x81, 3,	 8, 0, 10,	       /* endpoint 0x81, interrupt, 8 bytes */
};

static void test_find_report(void)
{
	struct usb_hid_iface f;
	u8 c[sizeof(tablet_config)];

	check(usb_hid_find_report(tablet_config, sizeof(tablet_config), &f) == 0 &&
		  f.config_value == 1 && f.number == 0 && f.endpoint == 0x81 && f.max_packet == 8 &&
		  f.report_len == 74,
	      "tablet interface found with its 74-byte report descriptor");
	check(usb_hid_find_boot(tablet_config, sizeof(tablet_config), USB_HID_PROTOCOL_MOUSE, &f) <
		  0,
	      "a tablet is not a boot mouse");
	for (u32 i = 0; i < sizeof(c); i++)
		c[i] = tablet_config[i];
	c[18] = 6; /* the HID descriptor too short to hold its list */
	check(usb_hid_find_report(c, sizeof(c), &f) < 0, "a HID descriptor too short is refused");
	c[18] = 9;
	c[24] = 0x23; /* a class descriptor of another type: no report descriptor */
	check(usb_hid_find_report(c, sizeof(c), &f) < 0, "no report descriptor listed: refused");
	c[24] = 0x22;
	c[18] = 40; /* a length reaching past the configuration */
	check(usb_hid_find_report(c, sizeof(c), &f) < 0,
	      "a descriptor reaching past the configuration is refused");
}

static void test_absolute(void)
{
	struct pointer_state s;

	pointer_init(1280, 800);
	pointer_absolute(16384, 32767, 0, 32767, POINTER_LEFT);
	pointer_get(&s);
	check(s.x == 639 && s.y == 0 && s.buttons == POINTER_LEFT && s.presses == 1,
	      "absolute: the middle of the range is the middle of the screen, a press counted");
	pointer_absolute(32767, 32767, 32767, 32767, POINTER_LEFT);
	pointer_get(&s);
	check(s.x == 1279 && s.y == 799 && s.presses == 1,
	      "absolute: the range's end is the last pixel, a held button not counted again");
	pointer_absolute(99999, 32767, 5, 0, 0);
	pointer_get(&s);
	check(s.x == 1279 && s.y == 0 && s.buttons == 0,
	      "absolute: past the range is the edge, a range of 0 is 0");
}

int main(void)
{
	test_usages();
	test_reports();
	test_find();
	test_mouse();
	test_pointer();
	test_tablet();
	test_absolute();
	test_find_report();
	if (failures) {
		printf("usbhid_test: %d failures\n", failures);
		return 1;
	}
	printf("usbhid_test: all passed\n");
	return 0;
}
