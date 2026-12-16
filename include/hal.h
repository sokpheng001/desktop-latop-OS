/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Hardware abstraction layer. kernel/ talks to hardware only through these
 * functions; each board implements them in board/<board>/.
 */

#ifndef OS001_HAL_H
#define OS001_HAL_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Bring up the board's early devices (console first). Called once, from kernel_main,
 * with the device tree, or 0 if the firmware described the machine with ACPI tables
 * only: a board then touches no device at a fixed address, and waits for the tables to
 * name them (hal_acpi_devices).
 */
void hal_init(uptr dtb);

/* Write one raw byte to the console, waiting while the transmitter is busy. */
void hal_console_putc(char c);

/* Read one byte from the console without waiting. Returns -1 if none is available. */
int hal_console_getc(void);

/* Interrupt controller. Interrupt numbers are the controller's IDs (GIC: SGI 0-15, PPI 16-31, SPI
 * 32+). */
void hal_irq_enable(u32 irq);
void hal_irq_disable(u32 irq);
/*
 * Claim the highest-priority pending interrupt. Returns its number and stores a token
 * for hal_irq_complete, or returns -1 if nothing is pending.
 */
int hal_irq_claim(u32 *token);
void hal_irq_complete(u32 token);
/* Make irq pending from software: an SGI is sent to this core, any other ID is set pending. */
void hal_irq_raise(u32 irq);
/* Number of interrupt IDs the controller supports. */
u32 hal_irq_count(void);

/* Periodic timer and free-running counter. */
u32 hal_timer_irq(void);      /* interrupt number of the tick timer */
void hal_timer_start(u32 hz); /* start periodic interrupts at hz */
void hal_timer_ack(void);     /* from the timer interrupt: clear it and schedule the next */
u64 hal_counter(void);	      /* monotonic counter value */
u64 hal_counter_freq(void);   /* counter frequency in Hz */

/* A physical address range of device registers, mapped uncached by the MMU. */
struct hal_mmio_range {
	uptr base;
	usize size;
};

/* The board's device register ranges; returns how many entries *ranges points to. */
int hal_mmio_ranges(const struct hal_mmio_range **ranges);

/*
 * Find and set up the board's other devices (storage and so on), using the Device Tree
 * at dtb (0 if none). Called once, after the MMU, heap and threads are up.
 */
void hal_devices_init(uptr dtb);

struct acpi_spcr;
struct acpi_gic;
struct acpi_gtdt;
struct acpi_mcfg;
struct aml_mmio_device;
struct aml_window;

/* What the ACPI tables name (kernel/acpi.c); a pointer is NULL if the table has none. */
struct hal_acpi {
	const struct acpi_spcr *spcr;	      /* serial port */
	const struct acpi_gic *gic;	      /* interrupt controller */
	const struct acpi_gtdt *gtdt;	      /* timers */
	const struct aml_mmio_device *virtio; /* virtio-mmio devices in the DSDT */
	int nvirtio;
	const struct acpi_mcfg *mcfg;	      /* PCI Express configuration space */
	const struct aml_window *pci_windows; /* the PCI host bridges' memory windows */
	int npci_windows;
	const struct aml_mmio_device *xhci; /* USB controllers not on PCI (PNP0D10) */
	int nxhci;
};

/*
 * The board uses what the ACPI tables name instead of its fixed addresses and interrupt
 * numbers, and its device tree's devices, where it can, and reports what it did. Called
 * once, before any interrupt is enabled; nothing in *acpi is kept after it returns.
 */
void hal_acpi_devices(const struct hal_acpi *acpi);

/*
 * Switch the machine off, or restart it. They return only if the board has no way to do
 * it, or the machine did not react (the caller reports it).
 */
void hal_poweroff(void);
void hal_reboot(void);

/* Short, stable board identifier, e.g. "qemu-virt" (shown at boot and in logs). */
const char *hal_board_name(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_HAL_H */
