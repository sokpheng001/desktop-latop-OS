/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for the USB HID boot protocol code (drivers/usb/hid.c) and the pointer layer
 * (kernel/pointer.c): the usage table, keyboard reports turned into presses and
 * releases, mouse reports, the pointer kept inside the screen, and the search for a boot
 * interface in configuration descriptors, including damaged and hostile ones that must
 * be rejected without reading past what the device sent.
 */

#include "drivers/usb_hid.h"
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

int main(void)
{
	test_usages();
	test_reports();
	test_find();
	test_mouse();
	test_pointer();
	if (failures) {
		printf("usbhid_test: %d failures\n", failures);
		return 1;
	}
	printf("usbhid_test: all passed\n");
	return 0;
}
