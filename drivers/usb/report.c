/*
 * Project: Wyrm OS
 * Date: 2026-12-15
 * Authors: kwan, oda, sokpheng001
 *
 * USB HID report descriptor parser for tablet-like pointers, written from the "Device
 * Class Definition for Human Interface Devices (HID)" 1.11, section 6.2.2 (items, the
 * parser's global and local state, main items), and the HID Usage Tables 1.12 (Generic
 * Desktop page 0x01: X 0x30, Y 0x31; Button page 0x09). Section numbers below refer to
 * HID 1.11. Only input reports are followed; output and feature items are skipped.
 */

#include "drivers/usb_report.h"

/* Item prefix (6.2.2.2): bSize in bits 1:0 (0, 1, 2 or 4 bytes), bType 3:2, bTag 7:4. */
#define ITEM_LONG	 0xfeu /* long item (6.2.2.3): size byte, tag byte, data */
#define TYPE_MAIN	 0u
#define TYPE_GLOBAL	 1u
#define TYPE_LOCAL	 2u
#define MAIN_INPUT	 0x8u
#define MAIN_COLLECTION	 0xau
#define MAIN_END_COLL	 0xcu
#define GLOBAL_PAGE	 0x0u
#define GLOBAL_LOG_MIN	 0x1u
#define GLOBAL_LOG_MAX	 0x2u
#define GLOBAL_SIZE	 0x7u
#define GLOBAL_ID	 0x8u
#define GLOBAL_COUNT	 0x9u
#define GLOBAL_PUSH	 0xau
#define GLOBAL_POP	 0xbu
#define LOCAL_USAGE	 0x0u
#define LOCAL_USAGE_MIN	 0x1u
#define LOCAL_USAGE_MAX	 0x2u
#define INPUT_CONSTANT	 (1u << 0) /* Input item data bits (6.2.2.5) */
#define INPUT_VARIABLE	 (1u << 1)
#define INPUT_RELATIVE	 (1u << 2)
#define PAGE_DESKTOP	 0x01u
#define PAGE_BUTTON	 0x09u
#define USAGE_X		 0x30u
#define USAGE_Y		 0x31u
#define MAX_DEPTH	 8u  /* nested collections, and the Push stack */
#define MAX_USAGES	 16u /* usages listed before one main item */
#define MAX_REPORT_IDS	 16u /* report IDs whose lengths are tracked */
#define REPORT_MAX_BITS	 (USB_REPORT_MAX * 8u)
#define MAX_FIELD_BITS	 32u
#define MAX_REPORT_COUNT 255u

struct globals {
	u32 page;
	s32 min, max;
	u32 size, count, id;
};

struct locals {
	u32 usage[MAX_USAGES]; /* extended usages: page << 16 | id */
	u32 usages;
	u32 usage_min, usage_max;
	bool have_min, have_max;
};

/* Item data as unsigned, and sign-extended from its size (6.2.2.7: minimums and
 * maximums are signed). */
static u32 item_u(const u8 *d, u32 n)
{
	u32 v = 0;

	for (u32 i = 0; i < n; i++)
		v |= (u32)d[i] << (8 * i);
	return v;
}

static s32 item_s(const u8 *d, u32 n)
{
	u32 v = item_u(d, n);

	if (n == 1)
		return (s32)(s8)v;
	if (n == 2)
		return (s32)(s16)v;
	return (s32)v;
}

/* A local usage with no page of its own takes the current Usage Page (6.2.2.8). */
static u32 extend(u32 usage, u32 n, u32 page)
{
	return n == 4 ? usage : (page << 16 | (usage & 0xffffu));
}

/* The usage of field i of a main item: the listed usages in order (the last one
 * repeating), or else Usage Minimum + i up to Usage Maximum; 0 for none. */
static u32 field_usage(const struct locals *l, u32 i)
{
	if (l->usages)
		return l->usage[i < l->usages ? i : l->usages - 1];
	if (l->have_min && l->have_max && l->usage_min <= l->usage_max &&
	    i <= l->usage_max - l->usage_min)
		return l->usage_min + i;
	return 0;
}

/* Bits used so far in the input report with this ID (index 0: no ID). */
struct report_bits {
	u32 id[MAX_REPORT_IDS];
	u32 bits[MAX_REPORT_IDS];
	u32 n;
};

static u32 *bits_of(struct report_bits *r, u32 id)
{
	for (u32 i = 0; i < r->n; i++)
		if (r->id[i] == id)
			return &r->bits[i];
	if (r->n == MAX_REPORT_IDS)
		return 0;
	r->id[r->n] = id;
	r->bits[r->n] = 0;
	return &r->bits[r->n++];
}

/* One Input item: place its fields in the report and note X, Y and buttons. */
static bool input_item(u32 flags, const struct globals *g, const struct locals *l,
		       struct report_bits *r, struct usb_tablet *t, bool *have_x, bool *have_y)
{
	u32 *bits = bits_of(r, g->id);

	if (!bits || g->size == 0 || g->size > MAX_FIELD_BITS || g->count > MAX_REPORT_COUNT ||
	    *bits + g->size * g->count > REPORT_MAX_BITS - (g->id ? 8u : 0u))
		return false;
	u32 at = *bits;

	*bits += g->size * g->count;
	if ((flags & INPUT_CONSTANT) || !(flags & INPUT_VARIABLE))
		return true; /* padding, or an array (keys), not a pointer field */
	for (u32 i = 0; i < g->count; i++, at += g->size) {
		u32 u = field_usage(l, i);
		struct usb_report_field f = {(u16)at, (u8)g->size, g->min, g->max};

		if (u == (PAGE_DESKTOP << 16 | USAGE_X) && !(flags & INPUT_RELATIVE) && !*have_x &&
		    (!*have_y || t->report_id == g->id)) {
			t->x = f;
			t->report_id = (u8)g->id;
			*have_x = true;
		} else if (u == (PAGE_DESKTOP << 16 | USAGE_Y) && !(flags & INPUT_RELATIVE) &&
			   !*have_y && (!*have_x || t->report_id == g->id)) {
			t->y = f;
			t->report_id = (u8)g->id;
			*have_y = true;
		} else if (u >> 16 == PAGE_BUTTON && (u & 0xffffu) >= 1 &&
			   (u & 0xffffu) <= USB_TABLET_BUTTONS && g->size == 1) {
			u32 b = (u & 0xffffu) - 1;

			if (!(t->button_found & (1u << b))) {
				t->button_offset[b] = (u16)at;
				t->button_found |= (u8)(1u << b);
			}
		}
	}
	return true;
}

int usb_tablet_parse(const u8 *desc, u32 len, struct usb_tablet *t)
{
	struct globals g = {0}, stack[MAX_DEPTH];
	struct locals l = {0};
	struct report_bits r = {0};
	u32 depth = 0, pushed = 0, button_id = 0;
	bool have_x = false, have_y = false, button_id_set = false;

	*t = (struct usb_tablet){0};
	if (!desc || len == 0 || len > USB_REPORT_DESC_MAX)
		return -1;
	for (u32 at = 0; at < len;) {
		u8 prefix = desc[at];

		if (prefix == ITEM_LONG) {
			if (len - at < 3 || desc[at + 1] > len - at - 3)
				return -1;
			at += 3u + desc[at + 1];
			continue;
		}
		u32 n = prefix & 3u, type = (prefix >> 2) & 3u, tag = prefix >> 4;

		n = n == 3 ? 4 : n;
		if (n > len - at - 1)
			return -1; /* the data would reach past the descriptor */
		const u8 *d = desc + at + 1;

		at += 1 + n;
		if (type == TYPE_GLOBAL) {
			switch (tag) {
			case GLOBAL_PAGE:
				g.page = item_u(d, n) & 0xffffu;
				break;
			case GLOBAL_LOG_MIN:
				g.min = item_s(d, n);
				break;
			case GLOBAL_LOG_MAX:
				g.max = item_s(d, n);
				break;
			case GLOBAL_SIZE:
				g.size = item_u(d, n);
				break;
			case GLOBAL_COUNT:
				g.count = item_u(d, n);
				break;
			case GLOBAL_ID:
				g.id = item_u(d, n);
				if (g.id == 0 || g.id > 0xffu)
					return -1; /* 0 is reserved (6.2.2.7) */
				break;
			case GLOBAL_PUSH:
				if (pushed == MAX_DEPTH)
					return -1;
				stack[pushed++] = g;
				break;
			case GLOBAL_POP:
				if (pushed == 0)
					return -1;
				g = stack[--pushed];
				break;
			default:
				break; /* units, exponents, physical range: not needed */
			}
		} else if (type == TYPE_LOCAL) {
			u32 v = extend(item_u(d, n), n, g.page);

			if (tag == LOCAL_USAGE && l.usages < MAX_USAGES)
				l.usage[l.usages++] = v;
			else if (tag == LOCAL_USAGE_MIN) {
				l.usage_min = v;
				l.have_min = true;
			} else if (tag == LOCAL_USAGE_MAX) {
				l.usage_max = v;
				l.have_max = true;
			}
		} else if (type == TYPE_MAIN) {
			if (tag == MAIN_COLLECTION) {
				if (++depth > MAX_DEPTH)
					return -1;
			} else if (tag == MAIN_END_COLL) {
				if (depth == 0)
					return -1;
				depth--;
			} else if (tag == MAIN_INPUT) {
				u8 had = t->button_found;

				if (g.max < g.min ||
				    !input_item(item_u(d, n), &g, &l, &r, t, &have_x, &have_y))
					return -1;
				if (t->button_found != had && !button_id_set) {
					button_id = g.id;
					button_id_set = true;
				}
			}
			l = (struct locals){0}; /* locals end with each main item (6.2.2.8) */
		} else {
			return -1; /* reserved item type */
		}
	}
	if (!have_x || !have_y || depth != 0 || t->x.max <= t->x.min || t->y.max <= t->y.min)
		return -1;
	if (button_id_set && button_id != t->report_id)
		t->button_found = 0; /* buttons in another report: not followed */
	u32 *bits = bits_of(&r, t->report_id);

	t->report_bits = bits ? (u16)*bits : 0;
	return 0;
}

/* The field's bits (LSB first, 6.2.2.5's packing), sign-extended if its range is. */
static s64 field_value(const u8 *data, const struct usb_report_field *f)
{
	u64 v = 0;

	for (u32 i = 0; i < f->size; i++) {
		u32 bit = f->offset + i;

		v |= (u64)((data[bit / 8] >> (bit % 8)) & 1u) << i;
	}
	if (f->min < 0 && f->size < 64 && (v >> (f->size - 1)) & 1u)
		v |= ~(u64)0 << f->size;
	return f->min < 0 ? (s64)v : (s64)(u64)v;
}

/* The value as 0 to max - min, clamped into the declared range. */
static u32 position(const u8 *data, const struct usb_report_field *f)
{
	s64 v = field_value(data, f);

	v = v < f->min ? f->min : v > f->max ? f->max : v;
	return (u32)(v - f->min);
}

bool usb_tablet_report(const struct usb_tablet *t, const u8 *report, u32 len,
		       struct usb_tablet_pos *p)
{
	if (t->report_id) {
		if (len == 0 || report[0] != t->report_id)
			return false;
		report++;
		len--;
	}
	if ((u32)t->report_bits > len * 8u)
		return false;
	p->x = position(report, &t->x);
	p->x_range = (u32)((s64)t->x.max - t->x.min);
	p->y = position(report, &t->y);
	p->y_range = (u32)((s64)t->y.max - t->y.min);
	p->buttons = 0;
	for (u32 b = 0; b < USB_TABLET_BUTTONS; b++) {
		u32 bit = t->button_offset[b];

		if ((t->button_found & (1u << b)) && ((report[bit / 8] >> (bit % 8)) & 1u))
			p->buttons |= 1u << b;
	}
	return true;
}
