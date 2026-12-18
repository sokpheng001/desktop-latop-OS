/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Pointer input. The whole state is one 64-bit word (x, y, buttons, presses), written and
 * read with single atomic accesses, so a reader never sees a half-made update and the
 * writer (a driver's interrupt or the timer tick) needs no lock.
 */

#include "pointer.h"

/* Bits of the state word: x 15:0, y 31:16, buttons 39:32, presses 63:40. */
#define X_OF(w)	      ((u32)((w) & 0xffffu))
#define Y_OF(w)	      ((u32)(((w) >> 16) & 0xffffu))
#define BUTTONS_OF(w) ((u32)(((w) >> 32) & 0xffu))
#define PRESSES_OF(w) ((u32)((w) >> 40))
#define PRESSES_MASK  0xffffffu

static u64 state;
static u32 max_x, max_y;
static void (*listener)(u32 x, u32 y, u32 buttons);

static u64 pack(u32 x, u32 y, u32 buttons, u32 presses)
{
	return (u64)x | (u64)y << 16 | (u64)buttons << 32 | (u64)(presses & PRESSES_MASK) << 40;
}

void pointer_init(u32 width, u32 height)
{
	width = width == 0 ? 1 : width > POINTER_MAX_SIDE ? POINTER_MAX_SIDE : width;
	height = height == 0 ? 1 : height > POINTER_MAX_SIDE ? POINTER_MAX_SIDE : height;
	max_x = width - 1;
	max_y = height - 1;
	__atomic_store_n(&state, pack(width / 2, height / 2, 0, 0), __ATOMIC_RELEASE);
}

/* v + d kept within 0..max, without overflow for any d. */
static u32 move(u32 v, s32 d, u32 max)
{
	s64 n = (s64)v + d;

	return n<0 ? 0 : n>(s64) max ? max : (u32)n;
}

/* Store the new position and buttons, counting each button newly held as a press. */
static void store(u64 w, u32 x, u32 y, u32 buttons)
{
	u32 old = BUTTONS_OF(w), presses = PRESSES_OF(w);

	buttons &= POINTER_BUTTONS;
	for (u32 b = buttons & ~old; b; b &= b - 1)
		presses++; /* one per button newly held */
	__atomic_store_n(&state, pack(x, y, buttons, presses), __ATOMIC_RELEASE);

	void (*fn)(u32, u32, u32) = __atomic_load_n(&listener, __ATOMIC_ACQUIRE);

	if (fn)
		fn(x, y, buttons);
}

void pointer_event(s32 dx, s32 dy, u32 buttons)
{
	u64 w = __atomic_load_n(&state, __ATOMIC_ACQUIRE);

	store(w, move(X_OF(w), dx, max_x), move(Y_OF(w), dy, max_y), buttons);
}

/* v of 0..range scaled to 0..max (rounded down; v above range counts as range). */
static u32 scale(u32 v, u32 range, u32 max)
{
	if (range == 0)
		return 0;
	if (v > range)
		v = range;
	return (u32)((u64)v * max / range);
}

void pointer_absolute(u32 x, u32 x_range, u32 y, u32 y_range, u32 buttons)
{
	u64 w = __atomic_load_n(&state, __ATOMIC_ACQUIRE);

	store(w, scale(x, x_range, max_x), scale(y, y_range, max_y), buttons);
}

void pointer_set_listener(void (*fn)(u32 x, u32 y, u32 buttons))
{
	__atomic_store_n(&listener, fn, __ATOMIC_RELEASE);
}

void pointer_get(struct pointer_state *s)
{
	u64 w = __atomic_load_n(&state, __ATOMIC_ACQUIRE);

	s->x = X_OF(w);
	s->y = Y_OF(w);
	s->buttons = BUTTONS_OF(w);
	s->presses = PRESSES_OF(w);
}
