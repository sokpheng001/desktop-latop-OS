/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Key codes to characters, US layout, with Shift, Caps Lock and Ctrl (Ctrl+letter
 * gives the control character, e.g. Ctrl+C = 3). Characters wait in a ring buffer.
 */

#include "keyboard.h"
#include "arch.h"

/* Characters for key codes 0..KEYMAP_SIZE-1, without and with Shift; 0: no character. */
#define KEYMAP_SIZE 58u

static const char keymap[KEYMAP_SIZE] = {
    0,	  0,   '1', '2', '3', '4', '5', '6', '7', '8', '9',  '0', '-', '=',  '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p',  '[', ']', '\n', 0,
    'a',  's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,   '\\', 'z',
    'x',  'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,   '*',  0,	  ' ',
};

static const char keymap_shift[KEYMAP_SIZE] = {
    0,	  0,   '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',  '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,
    'A',  'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|',  'Z',
    'X',  'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,   '*', 0,	 ' ',
};

/* ASCII control characters are the letter's code with the top bits cleared. */
#define CTRL_MASK 0x1fu

static bool shift_left, shift_right, ctrl_left, ctrl_right, caps_lock;

static char buffer[KEYBOARD_BUFFER];
static u32 head, tail; /* free-running: head - tail characters are waiting */
static u64 dropped;

static void put(char c)
{
	if (head - tail == KEYBOARD_BUFFER) {
		dropped++;
		return;
	}
	buffer[head % KEYBOARD_BUFFER] = c;
	head++;
}

void keyboard_event(u32 code, bool pressed)
{
	unsigned long flags = arch_irq_save();

	switch (code) {
	case KEY_LEFTSHIFT:
		shift_left = pressed;
		break;
	case KEY_RIGHTSHIFT:
		shift_right = pressed;
		break;
	case KEY_LEFTCTRL:
		ctrl_left = pressed;
		break;
	case KEY_RIGHTCTRL:
		ctrl_right = pressed;
		break;
	case KEY_CAPSLOCK:
		if (pressed)
			caps_lock = !caps_lock;
		break;
	default:
		if (!pressed || code >= KEYMAP_SIZE || !keymap[code])
			break;

		char c = keymap[code];
		bool letter = c >= 'a' && c <= 'z';
		bool shift = shift_left || shift_right;

		/* Caps Lock affects letters only, and Shift undoes it. */
		if (shift != (letter && caps_lock))
			c = keymap_shift[code];
		if ((ctrl_left || ctrl_right) && letter)
			c = (char)(c & CTRL_MASK);
		put(c);
		break;
	}
	arch_irq_restore(flags);
}

int keyboard_getc(void)
{
	unsigned long flags = arch_irq_save();
	int c = -1;

	if (head != tail) {
		c = (unsigned char)buffer[tail % KEYBOARD_BUFFER];
		tail++;
	}
	arch_irq_restore(flags);
	return c;
}

u64 keyboard_dropped(void)
{
	return dropped;
}
