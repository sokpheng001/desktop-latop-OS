/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Pointer input (kernel/pointer.c): mouse drivers report movements and buttons, and the
 * kernel keeps one pointer position inside the screen, which programs read.
 */

#ifndef WYRM_POINTER_H
#define WYRM_POINTER_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Buttons, as bits of pointer_state.buttons (the order of the HID boot mouse, 1.11 B.2). */
#define POINTER_LEFT	(1u << 0)
#define POINTER_RIGHT	(1u << 1)
#define POINTER_MIDDLE	(1u << 2)
#define POINTER_BUTTONS (POINTER_LEFT | POINTER_RIGHT | POINTER_MIDDLE)

/* Largest screen side the pointer covers. */
#define POINTER_MAX_SIDE 16384u

struct pointer_state {
	u32 x, y;    /* 0,0 is the top left; always inside the screen */
	u32 buttons; /* POINTER_* held now */
	u32 presses; /* button presses so far (any button), counting up and wrapping */
};

/* The screen is width x height pixels (sides above POINTER_MAX_SIDE are cut to it, 0
 * becomes 1); the pointer starts in its middle with no buttons held. */
void pointer_init(u32 width, u32 height);

/*
 * A mouse moved by dx, dy (right and down are positive) and now holds buttons. The
 * position stays inside the screen; unknown button bits are dropped. Called by mouse
 * drivers, typically from an interrupt or the timer tick: one writer at a time.
 */
void pointer_event(s32 dx, s32 dy, u32 buttons);

/*
 * A tablet (an absolute pointer) is at x of 0..x_range and y of 0..y_range and holds
 * buttons: the pointer goes to the same place on the screen (0 the left or top edge,
 * the range the right or bottom one; values past the range count as the range, a range
 * of 0 as the edge). Same callers and rules as pointer_event.
 */
void pointer_absolute(u32 x, u32 x_range, u32 y, u32 y_range, u32 buttons);

/*
 * fn is called with the pointer's place and the buttons held after every movement or
 * button report (in the driver's context: keep it short); NULL stops the calls. The
 * console uses it to move the arrow and, on the desktop, the windows.
 */
void pointer_set_listener(void (*fn)(u32 x, u32 y, u32 buttons));

/* The pointer now, read whole (never half of one update and half of the next). */
void pointer_get(struct pointer_state *s);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_POINTER_H */
