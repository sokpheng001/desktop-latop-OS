/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * 16550 UART, written from the National Semiconductor PC16550D datasheet (register
 * map, line control, line status). Used by the UEFI loader and the x86_64 kernel.
 */

#include "drivers/uart16550.h"
#include "arch/x86_64/io.h"

#define UART_DATA     0u /* transmit/receive; with DLAB: divisor low byte */
#define UART_IER      1u /* interrupt enable; with DLAB: divisor high byte */
#define UART_FCR      2u /* FIFO control */
#define UART_LCR      3u /* line control */
#define UART_MCR      4u /* modem control */
#define UART_LSR      5u /* line status */
#define UART_LCR_8N1  0x03u
#define UART_LCR_DLAB 0x80u /* the first two registers become the baud rate divisor */
#define UART_FCR_ON   0xc7u /* FIFOs on and cleared, 14-byte receive trigger */
#define UART_MCR_ON   0x0bu /* DTR, RTS, OUT2 */
#define UART_LSR_DR   0x01u /* a received character is waiting */
#define UART_LSR_THRE 0x20u /* the transmit holding register is empty */

/* 115200 baud from the standard 1.8432 MHz clock (divisor = 1843200 / (16 * baud)). */
#define UART_DIVISOR_115200 1u

/* Polls of the line status before a character is given up. */
#define UART_POLLS 100000u

void uart16550_init(u16 base)
{
	outb((u16)(base + UART_IER), 0);
	outb((u16)(base + UART_LCR), UART_LCR_DLAB);
	outb((u16)(base + UART_DATA), UART_DIVISOR_115200);
	outb((u16)(base + UART_IER), 0);
	outb((u16)(base + UART_LCR), UART_LCR_8N1);
	outb((u16)(base + UART_FCR), UART_FCR_ON);
	outb((u16)(base + UART_MCR), UART_MCR_ON);
}

void uart16550_putc(u16 base, char c)
{
	for (u32 i = 0; i < UART_POLLS && !(inb((u16)(base + UART_LSR)) & UART_LSR_THRE); i++)
		;
	outb((u16)(base + UART_DATA), (u8)c);
}

int uart16550_getc(u16 base)
{
	if (!(inb((u16)(base + UART_LSR)) & UART_LSR_DR))
		return -1;
	return inb((u16)(base + UART_DATA));
}
