/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * The window manager (kernel/wm.c): windows with a title bar and rounded corners, kept in
 * a stacking order and drawn onto a surface (the screen's back buffer) over a desktop
 * colour. Each window's content is its own surface; nothing a window draws can reach
 * outside its content area, and a window covers those below it. The look follows
 * docs/DESIGN.md (light mode, solid colours for now; glass comes later).
 */

#ifndef WYRM_WM_H
#define WYRM_WM_H

#include "lib/gfx.h"
#include "types.h"

#ifndef __ASSEMBLY__

#define WM_MAX_WINDOWS 16u
#define WM_TITLE_MAX   40u		    /* characters of a title kept; longer titles are cut */
#define WM_TITLE_H     32		    /* title bar height in pixels */
#define WM_BORDER      1		    /* frame line around the window */
#define WM_RADIUS      22		    /* corner radius: the "Round" style of docs/DESIGN.md */
#define WM_MIN_W       (2 * WM_RADIUS + 80) /* smallest frame: room for the buttons */
#define WM_MIN_H       (WM_TITLE_H + WM_RADIUS + WM_BORDER)

/* Colours (0x00RRGGBB), light mode. */
#define WM_TITLE_BG   0xf4f4f7u
#define WM_TITLE_FG   0x1c1c24u
#define WM_FRAME_LINE 0xc4c4ceu
#define WM_CLOSE      0xe5484du
#define WM_MINIMISE   0xf2a93bu
#define WM_MAXIMISE   0x3fb06bu
#define WM_BUTTON_D   12 /* button diameter */

struct wm_window {
	u32 id;			    /* 0: the slot is free */
	struct gfx_rect frame;	    /* the whole window on the surface */
	struct gfx_surface content; /* what the window shows below its title bar */
	char title[WM_TITLE_MAX + 1];
};

struct wm {
	struct gfx_surface *surface; /* drawn onto */
	u32 desktop;		     /* colour where no window is */
	struct wm_window slots[WM_MAX_WINDOWS];
	u8 order[WM_MAX_WINDOWS]; /* slot numbers, bottom first */
	u32 count;		  /* windows open: order[0..count) */
	u32 next_id;
	/* The mouse (wm_pointer): buttons held at the last report, the window being dragged
	 * and where in its frame it was taken, and the window whose close button was
	 * pressed. */
	u32 buttons;
	u32 drag_id;
	s32 drag_dx, drag_dy;
	u32 close_id;
	/* Told of every rectangle of the surface that must be drawn again (NULL: nobody). */
	void (*damage)(void *ctx, struct gfx_rect r);
	void *damage_ctx;
};

/* Start with no windows on surface, the desktop in colour desktop. */
void wm_init(struct wm *wm, struct gfx_surface *surface, u32 desktop);

/* The content area of a window with this frame: below the title bar, inside the border. */
struct gfx_rect wm_content_rect(struct gfx_rect frame);

/*
 * Open a window with frame (at least WM_MIN_W x WM_MIN_H, at most GFX_COORD_MAX on a
 * side) and title on top of the others. pixels holds its content: the size of
 * wm_content_rect(frame), row by row, owned by the caller and kept while the window is
 * open. Returns its id, or 0 if the frame is too small or too large or no slot is free.
 */
u32 wm_open(struct wm *wm, struct gfx_rect frame, const char *title, u32 *pixels);

/* The window with this id, or NULL. */
struct wm_window *wm_find(struct wm *wm, u32 id);

/* Close, bring to the top, or move (its top-left to x, y within the coordinate limit) a
 * window. False if there is no such window. */
bool wm_close(struct wm *wm, u32 id);
bool wm_raise(struct wm *wm, u32 id);
bool wm_move(struct wm *wm, u32 id, s32 x, s32 y);

/* The window has changed r of its content (in content coordinates): drawn again. */
void wm_content_changed(struct wm *wm, u32 id, struct gfx_rect r);

/* The topmost window whose frame (with its rounded corners) holds x, y; 0 if none. */
u32 wm_window_at(const struct wm *wm, s32 x, s32 y);

/* True if pixel x, y lies inside frame with its corners rounded by radius. */
bool wm_frame_holds(struct gfx_rect frame, s32 radius, s32 x, s32 y);

/* Visible at least this much of a window's title bar when it is dragged, so it can
 * always be taken again. */
#define WM_KEEP_VISIBLE 48

/*
 * The mouse is at x, y holding buttons (POINTER_* bits of include/pointer.h). Pressing
 * the left button on a window focuses it and brings it to the top; on its title bar it
 * starts dragging the window until the button is let go (the title bar stays on the
 * surface); on its close button it arms closing, done when the button is let go on the
 * same button. Returns the id of a window whose close button was clicked (the caller
 * decides whether it closes), else 0.
 */
u32 wm_pointer(struct wm *wm, s32 x, s32 y, u32 buttons);

/* The focused window (the top one), which gets the keyboard; 0 if none. */
u32 wm_focused(const struct wm *wm);

/* Draw everything inside area of the surface: the desktop, then the windows from the
 * bottom up. */
void wm_draw(struct wm *wm, struct gfx_rect area);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_WM_H */
