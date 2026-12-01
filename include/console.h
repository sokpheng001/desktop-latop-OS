/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel console: routes kprintf output to the board console through the HAL.
 */

#ifndef OS001_CONSOLE_H
#define OS001_CONSOLE_H

#include "fb.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Call after hal_init(). From then on kprintf writes to the board console. */
void console_init(void);

/* Write len bytes to the console exactly as kprintf would (newline becomes CR+LF). */
void console_write(const char *buf, usize len);

/*
 * Also show console output on the screen fb (needs the heap). The output written so far
 * is replayed first (the last CONSOLE_EARLY_LOG bytes of it), so the screen shows the
 * boot messages too. Returns false if the screen is too small or out of memory.
 */
bool console_attach_screen(const struct fb *fb);

/* Bytes of output kept until a screen is attached. */
#define CONSOLE_EARLY_LOG 4096u

#endif /* !__ASSEMBLY__ */

#endif /* OS001_CONSOLE_H */
