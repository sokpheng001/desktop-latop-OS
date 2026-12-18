/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel console: connects kprintf to hal_console_putc and, once a screen is
 * attached, to a text console on it.
 */

#include "console.h"
#include "arch.h"
#include "fbcon.h"
#include "hal.h"
#include "heap.h"
#include "lib/kprintf.h"

/* Output before a screen is attached, kept for it: a ring of the latest bytes. */
static char early[CONSOLE_EARLY_LOG];
static usize early_len; /* bytes ever written to the ring */

static struct fbcon screen;
static bool on_screen;

/* Serial terminals need CR+LF to start a new line; kernel code just writes '\n'. */
static void console_sink(char c, void *ctx)
{
	(void)ctx;
	if (c == '\n')
		hal_console_putc('\r');
	hal_console_putc(c);

	/* Any thread or interrupt handler may print: one character at a time. */
	unsigned long flags = arch_irq_save();

	if (on_screen)
		fbcon_putc(&screen, c);
	else
		early[early_len++ % CONSOLE_EARLY_LOG] = c;
	arch_irq_restore(flags);
}

bool console_attach_screen(const struct fb *fb)
{
	usize ncells = fbcon_cells_needed(fb);
	char *cells = ncells ? kmalloc(ncells) : NULL;

	if (!cells || !fbcon_init(&screen, fb, cells, ncells)) {
		kfree(cells);
		return false;
	}

	unsigned long flags = arch_irq_save();
	usize start = early_len > CONSOLE_EARLY_LOG ? early_len - CONSOLE_EARLY_LOG : 0;

	for (usize i = start; i < early_len; i++)
		fbcon_putc(&screen, early[i % CONSOLE_EARLY_LOG]);
	on_screen = true;
	arch_irq_restore(flags);
	return true;
}

void console_write(const char *buf, usize len)
{
	for (usize i = 0; i < len; i++)
		console_sink(buf[i], NULL);
}

void console_write_untrusted(const char *buf, usize len)
{
	for (usize i = 0; i < len; i++) {
		u8 c = (u8)buf[i];

		console_sink((c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7f)) ? (char)c : '?',
			     NULL);
	}
}

/* ECMA-48 control sequences: erase the whole display, then cursor to row 1, column 1. */
#define CONSOLE_SERIAL_CLEAR "\x1b[2J\x1b[H"

void console_clear(void)
{
	for (const char *s = CONSOLE_SERIAL_CLEAR; *s; s++)
		hal_console_putc(*s);

	unsigned long flags = arch_irq_save();

	if (on_screen)
		fbcon_clear(&screen);
	arch_irq_restore(flags);
}

void console_init(void)
{
	kprintf_set_output(console_sink, NULL);
}
