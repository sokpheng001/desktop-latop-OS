/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel console: routes kprintf output to the board console through the HAL.
 */

#ifndef WYRM_CONSOLE_H
#define WYRM_CONSOLE_H

#include "fb.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Call after hal_init(). From then on kprintf writes to the board console. */
void console_init(void);

/* Write len bytes to the console exactly as kprintf would (newline becomes CR+LF). */
void console_write(const char *buf, usize len);

/*
 * Write text that came from outside the kernel (a program, a file on disk). Only
 * printable ASCII, newline and tab pass; every other byte is written as '?'. Terminal
 * control sequences (ESC and the other C0 and C1 controls) could otherwise move the
 * cursor, clear the screen or rewrite earlier lines, passing the text off as the
 * kernel's own, such as a permission prompt.
 */
void console_write_untrusted(const char *buf, usize len);

/*
 * Clear the console: the screen, if one is attached, is emptied with the cursor at the
 * top left, and the serial terminal is sent the same request (ECMA-48 "erase in
 * display" ESC [ 2 J, then "cursor position" ESC [ H). Only the kernel can do this:
 * console_write_untrusted never lets ESC through.
 */
void console_clear(void);

/*
 * Also show console output on the screen fb (needs the heap). The output written so far
 * is replayed first (the last CONSOLE_EARLY_LOG bytes of it), so the screen shows the
 * boot messages too. Returns false if the screen is too small or out of memory.
 */
bool console_attach_screen(const struct fb *fb);

/*
 * Switch the screen to the desktop: the text console moves into a window (its latest
 * lines kept) over the desktop, drawn by the window manager through the back buffer.
 * True if the desktop is shown (also when it already was); false without a screen
 * with a back buffer, or out of memory, and the console stays as it was.
 */
bool console_desktop(void);

/* True if typed keys are for the console: always, except on the desktop when another
 * window is focused (the keyboard goes only to the focused window). */
bool console_has_focus(void);

/* On the desktop, open the About window on top (or bring it there): it has the focus,
 * so keys no longer reach the console until its window is clicked. False if the
 * desktop is not shown or out of memory. */
bool console_about(void);

/* Bytes of output kept until a screen is attached. */
#define CONSOLE_EARLY_LOG 4096u

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_CONSOLE_H */
