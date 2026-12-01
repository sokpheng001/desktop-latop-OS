/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The OS-001 UEFI loader for x86_64 PCs (\EFI\BOOT\BOOTX64.EFI). So far it reports
 * itself and the firmware on the first serial port (COM1, programmed directly through
 * x86 port I/O) and on the firmware's text console (the screen), reads the memory map,
 * and stops. Loading the kernel comes next.
 */

#include "efi.h"
#include "version.h"

/*
 * COM1, a 16550-compatible UART at I/O port 0x3f8 (PC/AT convention; register layout
 * from the National Semiconductor PC16550D datasheet).
 */
#define COM1		    0x3f8u
#define UART_DATA	    0u /* transmit/receive; with DLAB: divisor low byte */
#define UART_IER	    1u /* interrupt enable; with DLAB: divisor high byte */
#define UART_FCR	    2u /* FIFO control */
#define UART_LCR	    3u /* line control */
#define UART_MCR	    4u /* modem control */
#define UART_LSR	    5u /* line status */
#define UART_LCR_8N1	    0x03u
#define UART_LCR_DLAB	    0x80u /* the first two registers become the baud divisor */
#define UART_FCR_ON	    0xc7u /* FIFOs on and cleared, 14-byte trigger */
#define UART_MCR_ON	    0x0bu /* DTR, RTS, OUT2 */
#define UART_LSR_THRE	    0x20u /* transmit holding register empty */
#define UART_DIVISOR_115200 1u	  /* 115200 baud from the 1.8432 MHz clock */

/* Polls of the line status before a character is given up (no UART present). */
#define UART_POLLS 100000u

static inline void outb(u16 port, u8 v)
{
	__asm__ volatile("outb %0, %1" ::"a"(v), "Nd"(port));
}

static inline u8 inb(u16 port)
{
	u8 v;

	__asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
	return v;
}

static void serial_init(void)
{
	outb(COM1 + UART_IER, 0);
	outb(COM1 + UART_LCR, UART_LCR_DLAB);
	outb(COM1 + UART_DATA, UART_DIVISOR_115200);
	outb(COM1 + UART_IER, 0);
	outb(COM1 + UART_LCR, UART_LCR_8N1);
	outb(COM1 + UART_FCR, UART_FCR_ON);
	outb(COM1 + UART_MCR, UART_MCR_ON);
}

static void serial_putc(char c)
{
	if (c == '\n')
		serial_putc('\r');
	for (u32 i = 0; i < UART_POLLS && !(inb(COM1 + UART_LSR) & UART_LSR_THRE); i++)
		;
	outb(COM1 + UART_DATA, (u8)c);
}

static void puts_serial(const char *s)
{
	while (*s)
		serial_putc(*s++);
}

static void put_dec(u64 v)
{
	char buf[21];
	int n = 0;

	do
		buf[n++] = (char)('0' + v % 10);
	while ((v /= 10) != 0);
	while (n)
		serial_putc(buf[--n]);
}

/* A UCS-2 firmware string, ASCII characters only (others as '?'). */
static void put_ucs2(const efi_char16 *s)
{
	for (; s && *s; s++)
		serial_putc(*s < 0x80 ? (char)*s : '?');
}

/* An ASCII string on the firmware's text console (converted to UCS-2). */
static void puts_console(struct efi_system_table *st, const char *s)
{
	efi_char16 buf[128];
	u32 n = 0;

	while (*s && n < 126) {
		if (*s == '\n')
			buf[n++] = '\r';
		buf[n++] = (efi_char16)*s++;
	}
	buf[n] = 0;
	st->con_out->output_string(st->con_out, buf);
}

/* Room for the firmware's memory map (descriptors are about 48 bytes each). */
#define MEMORY_MAP_SIZE 16384u

static u8 memory_map[MEMORY_MAP_SIZE] __attribute__((aligned(16)));

/* Report the usable RAM: conventional memory in the firmware's memory map. */
static void report_memory(struct efi_system_table *st)
{
	u64 size = sizeof(memory_map), key, desc_size;
	u32 desc_version;
	efi_status s = st->boot_services->get_memory_map(
	    &size, (struct efi_memory_descriptor *)memory_map, &key, &desc_size, &desc_version);

	if (s != EFI_SUCCESS || desc_size < sizeof(struct efi_memory_descriptor)) {
		puts_serial("Memory: cannot read the memory map\n");
		return;
	}

	u64 pages = 0, regions = 0;

	for (u64 off = 0; off + desc_size <= size; off += desc_size) {
		const struct efi_memory_descriptor *d = (const void *)(memory_map + off);

		if (d->type == EFI_CONVENTIONAL_MEMORY) {
			pages += d->number_of_pages;
			regions++;
		}
	}
	puts_serial("Memory: ");
	put_dec(pages * EFI_PAGE_SIZE >> 20);
	puts_serial(" MiB free in ");
	put_dec(regions);
	puts_serial(" regions (");
	put_dec(size / desc_size);
	puts_serial(" map entries)\n");
}

efi_status efi_main(efi_handle image, struct efi_system_table *st)
{
	(void)image;
	serial_init();
	puts_serial("\n" OS001_NAME " UEFI loader " OS001_VERSION "\n");
	puts_console(st, OS001_NAME " UEFI loader " OS001_VERSION "\n");

	puts_serial("UEFI:   ");
	put_dec(st->hdr.revision >> 16);
	serial_putc('.');
	put_dec((st->hdr.revision & 0xffffu) / 10);
	puts_serial(", firmware ");
	put_ucs2(st->firmware_vendor);
	puts_serial("\n");
	report_memory(st);

	/* The firmware resets the machine after 5 minutes unless the watchdog is stopped
	 * (7.5, SetWatchdogTimer); this loader waits forever. */
	st->boot_services->set_watchdog_timer(0, 0, 0, NULL);
	puts_serial("Loader: no kernel to start yet, halting\n");
	for (;;)
		__asm__ volatile("cli; hlt");
}
