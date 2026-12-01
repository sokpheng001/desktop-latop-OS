/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * 16550-compatible UART on x86 I/O ports (the PC serial ports, COM1 at 0x3f8), polled.
 */

#ifndef OS001_DRIVERS_UART16550_H
#define OS001_DRIVERS_UART16550_H

#include "types.h"

#ifndef __ASSEMBLY__

/* The first PC serial port (PC/AT convention). */
#define UART16550_COM1 0x3f8u

/* Set up the UART at I/O port base: 115200 baud, 8 data bits, no parity, 1 stop bit. */
void uart16550_init(u16 base);

/* Send c, waiting until the transmitter has room (a bounded wait: no UART, no hang). */
void uart16550_putc(u16 base, char c);

/* The next received character, or -1 if there is none. */
int uart16550_getc(u16 base);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_UART16550_H */
