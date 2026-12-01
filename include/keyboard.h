/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Keyboard input: keyboard drivers report key presses and releases by key code, and
 * the kernel turns them into characters (US layout) that programs read in order.
 */

#ifndef OS001_KEYBOARD_H
#define OS001_KEYBOARD_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Key codes: the numbering virtio-input uses for keys (OASIS virtio 1.2, 5.8: the
 * "evdev" event codes). Drivers for other keyboards translate to these.
 */
#define KEY_ESC	       1u
#define KEY_1	       2u /* 2-11: digits 1-9, 0 */
#define KEY_BACKSPACE  14u
#define KEY_TAB	       15u
#define KEY_ENTER      28u
#define KEY_LEFTCTRL   29u
#define KEY_A	       30u
#define KEY_LEFTSHIFT  42u
#define KEY_RIGHTSHIFT 54u
#define KEY_LEFTALT    56u
#define KEY_SPACE      57u
#define KEY_CAPSLOCK   58u
#define KEY_RIGHTCTRL  97u

/* Characters buffered until read; more are dropped. */
#define KEYBOARD_BUFFER 256u

/*
 * A key was pressed (pressed = true, also for auto-repeat) or released. Called by
 * keyboard drivers, typically from their interrupt handler.
 */
void keyboard_event(u32 code, bool pressed);

/* The next character typed, or -1 if there is none yet. Enter gives '\n'. */
int keyboard_getc(void);

/* Characters dropped because the buffer was full. */
u64 keyboard_dropped(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_KEYBOARD_H */
