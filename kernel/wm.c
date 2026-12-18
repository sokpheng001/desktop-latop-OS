/*
 * Project: Wyrm OS
 * Date: 2026-12-18
 * Authors: kwan, oda, sokpheng001
 *
 * Window manager. Windows are drawn back to front (the painter's algorithm) into the
 * area that needs it, every drawing call clipped to that area and to the window's own
 * frame, so a window never paints outside itself and a higher window always ends up on
 * top. Rounded corners are tested per pixel against a circle, using pixel centres, so
 * all four corners are mirror images of each other.
 */

#include "wm.h"

#define TEXT_SCALE   2
#define BUTTON_LEFT  12 /* the first button's left edge, from the frame's */
#define BUTTON_STEP  20 /* from one button to the next */
#define TITLE_MARGIN 76 /* kept free of title text on each side (the buttons' side) */

static void tell(struct wm *wm, struct gfx_rect r)
{
	if (wm->damage && !gfx_rect_empty(r))
		wm->damage(wm->damage_ctx, r);
}

void wm_init(struct wm *wm, struct gfx_surface *surface, u32 desktop)
{
	wm->surface = surface;
	wm->desktop = desktop;
	wm->count = 0;
	wm->next_id = 1;
	wm->damage = NULL;
	wm->damage_ctx = NULL;
	for (u32 i = 0; i < WM_MAX_WINDOWS; i++)
		wm->slots[i].id = 0;
}

struct gfx_rect wm_content_rect(struct gfx_rect frame)
{
	struct gfx_rect r = {frame.x + WM_BORDER, frame.y + WM_TITLE_H, frame.w - 2 * WM_BORDER,
			     frame.h - WM_TITLE_H - WM_BORDER};

	return r;
}

/* radius, but no more than half the frame's width or height (and not below 0). */
static s32 corner(struct gfx_rect frame, s32 radius)
{
	s32 r = radius;

	if (r > frame.w / 2)
		r = frame.w / 2;
	if (r > frame.h / 2)
		r = frame.h / 2;
	return r < 0 ? 0 : r;
}

bool wm_frame_holds(struct gfx_rect frame, s32 radius, s32 x, s32 y)
{
	if (gfx_rect_empty(frame) || x < frame.x || y < frame.y ||
	    (s64)x >= (s64)frame.x + frame.w || (s64)y >= (s64)frame.y + frame.h)
		return false;

	s32 r = corner(frame, radius);
	s64 left = (s64)frame.x + r, right = (s64)frame.x + frame.w - r;
	s64 top = (s64)frame.y + r, bottom = (s64)frame.y + frame.h - r;
	s64 cx = x < left ? left : x >= right ? right : x;
	s64 cy = y < top ? top : y >= bottom ? bottom : y;

	if (cx == x || cy == y)
		return true; /* not in a corner square */
	/* Pixel centre against the circle, in half pixels: (2x + 1 - 2cx)^2 + ... <= (2r)^2. */
	s64 dx = 2 * (s64)x + 1 - 2 * cx, dy = 2 * (s64)y + 1 - 2 * cy;

	return dx * dx + dy * dy <= 4 * (s64)r * r;
}

/* Pixels from the frame's left (and right) edge to its rounded outline, on row y. */
static s32 inset(struct gfx_rect frame, s32 radius, s32 y)
{
	s32 r = corner(frame, radius), i = 0;

	while (i < r && !wm_frame_holds(frame, radius, frame.x + i, y))
		i++;
	return i;
}

/* Fill frame with its corners rounded, inside clip. */
static void fill_round(struct gfx_surface *s, struct gfx_rect clip, struct gfx_rect frame,
		       s32 radius, u32 color)
{
	struct gfx_rect rows = gfx_rect_intersect(frame, clip);

	for (s32 y = rows.y; y < rows.y + rows.h; y++) {
		s32 in = inset(frame, radius, y);
		struct gfx_rect span = {frame.x + in, y, frame.w - 2 * in, 1};

		gfx_fill_rect(s, clip, span, color);
	}
}

/* A round button of diameter WM_BUTTON_D with its top-left at x, y. */
static void button(struct gfx_surface *s, struct gfx_rect clip, s32 x, s32 y, u32 color)
{
	for (s32 dy = 0; dy < WM_BUTTON_D; dy++)
		for (s32 dx = 0; dx < WM_BUTTON_D; dx++) {
			s32 ex = 2 * dx + 1 - WM_BUTTON_D, ey = 2 * dy + 1 - WM_BUTTON_D;
			struct gfx_rect px = {x + dx, y + dy, 1, 1};

			if (ex * ex + ey * ey <= WM_BUTTON_D * WM_BUTTON_D)
				gfx_fill_rect(s, clip, px, color);
		}
}

static void draw_window(struct wm *wm, const struct wm_window *w, struct gfx_rect clip)
{
	struct gfx_surface *s = wm->surface;
	struct gfx_rect f = w->frame;
	struct gfx_rect inner = {f.x + WM_BORDER, f.y + WM_BORDER, f.w - 2 * WM_BORDER,
				 f.h - 2 * WM_BORDER};

	/* Nothing of this window may land outside its own frame. */
	clip = gfx_rect_intersect(clip, f);
	if (gfx_rect_empty(clip))
		return;
	fill_round(s, clip, f, WM_RADIUS, WM_FRAME_LINE);
	fill_round(s, clip, inner, WM_RADIUS - WM_BORDER, WM_TITLE_BG);
	struct gfx_rect line = {inner.x, f.y + WM_TITLE_H - 1, inner.w, 1};

	gfx_fill_rect(s, clip, line, WM_FRAME_LINE);

	/* The buttons on the left: close, minimise, maximise. */
	static const u32 colors[3] = {WM_CLOSE, WM_MINIMISE, WM_MAXIMISE};
	s32 by = f.y + (WM_TITLE_H - WM_BUTTON_D) / 2;

	for (s32 i = 0; i < 3; i++)
		button(s, clip, f.x + BUTTON_LEFT + i * BUTTON_STEP, by, colors[i]);

	/* The title, centred, cut to fit between the margins. */
	usize len = 0;

	while (w->title[len])
		len++;
	s32 room = f.w - 2 * TITLE_MARGIN, adv = (s32)GFX_TEXT_ADVANCE(TEXT_SCALE);

	if (room < 0)
		room = 0;
	if ((s64)len * adv > room)
		len = (usize)(room / adv);
	s32 tw = len ? (s32)len * adv - TEXT_SCALE : 0;
	struct gfx_rect bar = {inner.x, inner.y, inner.w, WM_TITLE_H - 1 - WM_BORDER};

	gfx_text(s, gfx_rect_intersect(clip, bar), f.x + (f.w - tw) / 2,
		 f.y + (WM_TITLE_H - (s32)FONT_HEIGHT * TEXT_SCALE) / 2, w->title, len, TEXT_SCALE,
		 WM_TITLE_FG);

	/* The content, row by row inside the rounded outline (its bottom corners). */
	struct gfx_rect c = wm_content_rect(f);
	struct gfx_rect rows = gfx_rect_intersect(c, clip);

	for (s32 y = rows.y; y < rows.y + rows.h; y++) {
		s32 in = inset(inner, WM_RADIUS - WM_BORDER, y);
		struct gfx_rect span = {inner.x + in, y, inner.w - 2 * in, 1};
		struct gfx_rect src = {0, y - c.y, c.w, 1};

		gfx_blit(s, gfx_rect_intersect(clip, span), c.x, y, &w->content, src);
	}
}

void wm_draw(struct wm *wm, struct gfx_rect area)
{
	struct gfx_rect clip = gfx_rect_intersect(area, gfx_surface_rect(wm->surface));

	if (gfx_rect_empty(clip))
		return;
	gfx_fill_rect(wm->surface, clip, clip, wm->desktop);
	for (u32 i = 0; i < wm->count; i++)
		draw_window(wm, &wm->slots[wm->order[i]], clip);
}

struct wm_window *wm_find(struct wm *wm, u32 id)
{
	for (u32 i = 0; id && i < WM_MAX_WINDOWS; i++)
		if (wm->slots[i].id == id)
			return &wm->slots[i];
	return NULL;
}

/* Where slot is in the stacking order (it must be open). */
static u32 position(const struct wm *wm, u32 slot)
{
	u32 i = 0;

	while (i < wm->count && wm->order[i] != slot)
		i++;
	return i;
}

u32 wm_open(struct wm *wm, struct gfx_rect frame, const char *title, u32 *pixels)
{
	if (frame.w < WM_MIN_W || frame.h < WM_MIN_H || frame.w > GFX_COORD_MAX ||
	    frame.h > GFX_COORD_MAX || frame.x < -GFX_COORD_MAX || frame.x > GFX_COORD_MAX ||
	    frame.y < -GFX_COORD_MAX || frame.y > GFX_COORD_MAX || !pixels)
		return 0;

	u32 slot = 0;

	while (slot < WM_MAX_WINDOWS && wm->slots[slot].id)
		slot++;
	if (slot == WM_MAX_WINDOWS)
		return 0;

	struct wm_window *w = &wm->slots[slot];
	struct gfx_rect c = wm_content_rect(frame);
	usize n = 0;

	w->frame = frame;
	w->content = (struct gfx_surface){pixels, (u32)c.w, (u32)c.h, (u32)c.w};
	while (title && title[n] && n < WM_TITLE_MAX) {
		char ch = title[n];

		w->title[n++] = ch >= 0x20 && ch < 0x7f ? ch : '?'; /* printable only */
	}
	w->title[n] = '\0';
	w->id = wm->next_id++;
	if (wm->next_id == 0)
		wm->next_id = 1; /* 0 means "no window" */
	wm->order[wm->count++] = (u8)slot;
	tell(wm, frame);
	return w->id;
}

bool wm_close(struct wm *wm, u32 id)
{
	struct wm_window *w = wm_find(wm, id);

	if (!w)
		return false;
	u32 slot = (u32)(w - wm->slots);

	for (u32 i = position(wm, slot); i + 1 < wm->count; i++)
		wm->order[i] = wm->order[i + 1];
	wm->count--;
	w->id = 0;
	tell(wm, w->frame);
	return true;
}

bool wm_raise(struct wm *wm, u32 id)
{
	struct wm_window *w = wm_find(wm, id);

	if (!w)
		return false;
	u32 slot = (u32)(w - wm->slots), i = position(wm, slot);

	if (i + 1 == wm->count)
		return true; /* already on top */
	for (; i + 1 < wm->count; i++)
		wm->order[i] = wm->order[i + 1];
	wm->order[wm->count - 1] = (u8)slot;
	tell(wm, w->frame);
	return true;
}

bool wm_move(struct wm *wm, u32 id, s32 x, s32 y)
{
	struct wm_window *w = wm_find(wm, id);

	if (!w)
		return false;
	x = x < -GFX_COORD_MAX ? -GFX_COORD_MAX : x > GFX_COORD_MAX ? GFX_COORD_MAX : x;
	y = y < -GFX_COORD_MAX ? -GFX_COORD_MAX : y > GFX_COORD_MAX ? GFX_COORD_MAX : y;
	tell(wm, w->frame);
	w->frame.x = x;
	w->frame.y = y;
	tell(wm, w->frame);
	return true;
}

void wm_content_changed(struct wm *wm, u32 id, struct gfx_rect r)
{
	struct wm_window *w = wm_find(wm, id);

	if (!w)
		return;
	struct gfx_rect c = wm_content_rect(w->frame);
	struct gfx_rect local = {0, 0, c.w, c.h};

	r = gfx_rect_intersect(r, local);
	if (gfx_rect_empty(r))
		return;
	r.x += c.x;
	r.y += c.y;
	tell(wm, r);
}

u32 wm_window_at(const struct wm *wm, s32 x, s32 y)
{
	for (u32 i = wm->count; i-- > 0;) {
		const struct wm_window *w = &wm->slots[wm->order[i]];

		if (wm_frame_holds(w->frame, WM_RADIUS, x, y))
			return w->id;
	}
	return 0;
}
