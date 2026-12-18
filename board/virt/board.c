/*
 * Project: Wyrm OS
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * HAL implementation for the QEMU virt board.
 */

#include "arch.h"
#include "block.h"
#include "board.h"
#include "compiler.h"
#include "fb.h"
#include "drivers/arm_gtimer.h"
#include "drivers/fw_cfg.h"
#include "drivers/gicv2.h"
#include "drivers/gicv3.h"
#include "drivers/ahci.h"
#include "drivers/nvme.h"
#include "drivers/pci.h"
#include "drivers/virtio_pci.h"
#include "drivers/xhci.h"
#include "drivers/pl011.h"
#include "drivers/ramfb.h"
#include "drivers/virtio.h"
#include "hal.h"
#include "lib/acpi.h"
#include "lib/aml.h"
#include "lib/fdt.h"
#include "lib/kprintf.h"
#include "mem.h"
#include "random.h"
#include "time.h"
#include "vm.h"

#define CONSOLE_BAUD 115200u

/* Not const: with ACPI firmware the tables' addresses replace these (hal_acpi_devices). */
static struct gicv2 gic = {
    .dist_base = BOARD_GICD_BASE,
    .cpu_base = BOARD_GICC_BASE,
};

/* A GICv3 machine (gic-version=3) instead, told apart by the distributor's ID. */
static struct gicv3 gic3 = {
    .dist_base = BOARD_GICD_BASE,
    .redist_base = BOARD_GICR_BASE,
};
static u32 gic_version;	  /* 2 or 3; 0 if no GIC could be set up */
static bool gic_reported; /* the GIC line was printed (from the MADT) */

/* GICv3 INTIDs 1020-1023 are special: nothing to handle (IHI 0069H, 2.2.1). */
#define GICV3_SPECIAL_FIRST 1020u
/* A GICv3's redistributor frames for one core (RD_base and SGI_base). */
#define GICR_REG_SIZE	    0x20000u

static struct pl011 console = {
    .base = BOARD_UART_BASE,
    .clock_hz = BOARD_UART_CLOCK_HZ,
};
static bool serial_on; /* the PL011 is set up and written */

/*
 * ACPI-only boots (no device tree): nothing is assumed at the board's fixed addresses,
 * as a virtual machine that is not QEMU (Apple's Virtualization framework) may have
 * nothing there and fault. The serial port comes from the SPCR and the GIC from the
 * MADT (hal_acpi_devices).
 */
static bool acpi_only;

/*
 * The boot report, kept from the first byte, so a console found later (the SPCR's
 * serial port, a virtio console) still shows all of it. Recording stops when full.
 */
#define BOOT_LOG_SIZE 16384u
static char boot_log[BOOT_LOG_SIZE];
static usize boot_log_len;
static bool boot_log_cut; /* bytes came after it was full */

/* A virtio console over PCI, once found: Apple's Virtualization framework gives its
 * serial port this way. */
static struct virtio_console vconsole;

/* The boot report so far, written to out. */
static void boot_log_replay(void (*out)(void *ctx, char c), void *ctx)
{
	static const char cut[] = "\r\n[the rest of the boot report was not kept]\r\n";

	for (usize i = 0; i < boot_log_len; i++)
		out(ctx, boot_log[i]);
	for (usize i = 0; boot_log_cut && i < sizeof(cut) - 1; i++)
		out(ctx, cut[i]);
}

static void serial_out(void *ctx, char c)
{
	pl011_putc(ctx, c);
}

static void vconsole_out(void *ctx, char c)
{
	virtio_console_putc(ctx, c);
}

void hal_init(uptr dtb)
{
	acpi_only = dtb == 0;
	if (acpi_only)
		return;
	pl011_init(&console, CONSOLE_BAUD);
	serial_on = true;
	if (gic_arch_version(BOARD_GICD_BASE) >= 3) {
		gic_version = gicv3_init(&gic3) ? 3 : 0;
	} else {
		gicv2_init(&gic);
		gic_version = 2;
	}
}

void hal_console_putc(char c)
{
	unsigned long flags = arch_irq_save();

	if (boot_log_len < BOOT_LOG_SIZE)
		boot_log[boot_log_len++] = c;
	else
		boot_log_cut = true;
	arch_irq_restore(flags);
	if (serial_on)
		pl011_putc(&console, c);
	virtio_console_putc(&vconsole, c);
}

int hal_console_getc(void)
{
	int c = serial_on ? pl011_getc(&console) : -1;

	return c >= 0 ? c : virtio_console_getc(&vconsole);
}

static const struct hal_mmio_range mmio_ranges[] = {
    {BOARD_MMIO_BASE, BOARD_MMIO_SIZE},
};

int hal_mmio_ranges(const struct hal_mmio_range **ranges)
{
	*ranges = mmio_ranges;
	return (int)ARRAY_SIZE(mmio_ranges);
}

/* The disk, if QEMU was given one, registered with the block layer as "vda". */
static struct virtio_blk disk;
static bool have_disk;
static struct virtio_input keyboard;
static bool have_keyboard;

static int disk_read(void *ctx, u64 sector, void *buf, u32 count)
{
	return virtio_blk_rw(ctx, sector, buf, count, false);
}

static int disk_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	/* The device only reads buf for a write. */
	return virtio_blk_rw(ctx, sector, (void *)(uptr)buf, count, true);
}

static struct block_dev disk_dev = {
    .name = "vda",
    .sector_size = VIRTIO_BLK_SECTOR_SIZE,
    .ctx = &disk,
    .read = disk_read,
    .write = disk_write,
};

/* GIC interrupt number for a device's Device Tree interrupt specifier; 0 if none. */
static u32 dt_irq(const struct fdt_device *d)
{
	if (d->irq_cells < 2)
		return 0;
	if (d->irq[0] == BOARD_DT_IRQ_SPI)
		return BOARD_GIC_FIRST_SPI + d->irq[1];
	if (d->irq[0] == BOARD_DT_IRQ_PPI)
		return BOARD_GIC_FIRST_PPI + d->irq[1];
	return 0;
}

/* True if [base, base + size) lies inside the device range the MMU maps. */
static bool in_mmio(u64 base, u64 size)
{
	return base >= BOARD_MMIO_BASE && size <= BOARD_MMIO_SIZE &&
	       base - BOARD_MMIO_BASE <= BOARD_MMIO_SIZE - size;
}

static struct fb screen;

/* QEMU's ramfb display (-device ramfb), set up through the fw_cfg device. */
static void screen_init(uptr dtb)
{
	struct fdt_device dev;
	struct fw_cfg fw;

	if (fb_get())
		return; /* the screen the UEFI firmware set up (kernel/main.c) */
	if (!dtb || fdt_find_compatible((const void *)dtb, "qemu,fw-cfg-mmio", &dev, 1) < 1 ||
	    !in_mmio(dev.base, dev.size) || !fw_cfg_probe(&fw, (uptr)dev.base)) {
		kprintf("Screen: none (no fw_cfg device)\n");
		return;
	}
	if (!ramfb_init(&fw, BOARD_SCREEN_WIDTH, BOARD_SCREEN_HEIGHT, &screen)) {
		kprintf("Screen: none (no ramfb device)\n");
		return;
	}
	fb_register(&screen);
	kprintf("Screen: %ux%u ramfb, 32-bit pixels at %p\n", screen.width, screen.height,
		(void *)screen.base);
}

/* Size of a PL011's and a GICv2 CPU interface's registers (PL011 TRM 3.2; GIC v2 4.1.1). */
#define PL011_REG_SIZE 0x1000u
#define GICD_REG_SIZE  0x1000u
#define GICC_REG_SIZE  0x2000u

/* The tick timer's interrupt: the board's, or the GTDT's (hal_acpi_devices). */
static u32 timer_irq = BOARD_TIMER_IRQ;

/*
 * The non-secure EL1 physical timer is a PPI (16-31) on every GIC; the GIC drivers leave
 * PPIs level-sensitive, as the generic timer's output is (Arm ARM D11.2.4).
 */
static void acpi_timer(const struct acpi_gtdt *t)
{
	if (t->el1_ns_gsiv >= BOARD_GIC_FIRST_PPI && t->el1_ns_gsiv < BOARD_GIC_FIRST_SPI &&
	    !(t->el1_ns_flags & ACPI_GTDT_EDGE)) {
		timer_irq = t->el1_ns_gsiv;
		kprintf("Timer:  EL1 physical timer on GSI %u, level, active %s (GTDT)\n",
			timer_irq, (t->el1_ns_flags & ACPI_GTDT_ACTIVE_LOW) ? "low" : "high");
	} else {
		kprintf("Timer:  the GTDT's timer interrupt (GSI %u, flags %u) is not usable; "
			"keeping GSI %u\n",
			t->el1_ns_gsiv, t->el1_ns_flags, timer_irq);
	}
}

/* virtio-mmio devices from the DSDT, for hal_devices_init without a device tree. */
static struct aml_mmio_device acpi_virtio[BOARD_VIRTIO_MAX];
/* USB controllers ACPI names outside PCI (PNP0D10): the first one usable is taken. */
#define BOARD_ACPI_XHCI_MAX 4
static struct aml_mmio_device acpi_xhci[BOARD_ACPI_XHCI_MAX];
static int acpi_xhci_count;
static int acpi_virtio_count = -1; /* -1: none from ACPI */

/* The PCI Express configuration space from the MCFG, for hal_devices_init. */
static struct acpi_mcfg acpi_pci;
static bool have_acpi_pci;

/*
 * The host bridge's memory windows (from the DSDT or the device tree), where PCI
 * addresses are the CPU's: every BAR a driver maps must lie inside one. -1: unknown.
 */
#define PCI_WINDOWS_MAX 8

static struct {
	u64 base, size;
} pci_windows[PCI_WINDOWS_MAX];
static int pci_window_count = -1;

static void pci_add_window(u64 base, u64 size, u64 translation)
{
	if (pci_window_count < 0)
		pci_window_count = 0;
	/* Drivers take a BAR's PCI address as the CPU's: only untranslated windows. */
	if (translation != 0 || pci_window_count == PCI_WINDOWS_MAX || base + size < base)
		return;
	pci_windows[pci_window_count].base = base;
	pci_windows[pci_window_count].size = size;
	pci_window_count++;
}

/*
 * ACPI-only boots: the GIC the MADT names, its version from the distributor's own ID
 * (which must agree with the MADT's, 0 meaning unspecified), set up only if all its
 * registers lie in the device window.
 */
static void acpi_gic(const struct acpi_gic *g)
{
	gic_reported = true;
	if (!g) {
		kprintf("GIC:    none in the MADT: no interrupts\n");
		return;
	}
	u32 v = in_mmio(g->dist_base, GICD_REG_SIZE) ? gic_arch_version((uptr)g->dist_base) : 0;

	if (v >= 3 && (g->version == 0 || g->version >= 3) &&
	    in_mmio(g->redist_base, GICR_REG_SIZE)) {
		gic3.dist_base = (uptr)g->dist_base;
		gic3.redist_base = (uptr)g->redist_base;
		gic_version = gicv3_init(&gic3) ? 3 : 0;
	} else if (v == 2 && (g->version == 0 || g->version == 2) &&
		   in_mmio(g->cpu_base, GICC_REG_SIZE)) {
		gic.dist_base = (uptr)g->dist_base;
		gic.cpu_base = (uptr)g->cpu_base;
		gicv2_init(&gic);
		gic_version = 2;
	}
	if (gic_version == 3)
		kprintf("GIC:    v3, distributor at %p, redistributors at %p, %u CPU%s (MADT)\n",
			(void *)gic3.dist_base, (void *)gic3.redist_base, g->cpus,
			g->cpus == 1 ? "" : "s");
	else if (gic_version == 2)
		kprintf("GIC:    v2, distributor at %p, CPU interface at %p, %u CPU%s (MADT)\n",
			(void *)gic.dist_base, (void *)gic.cpu_base, g->cpus,
			g->cpus == 1 ? "" : "s");
	else
		kprintf("GIC:    the MADT's GIC (version %u at %p) cannot be used: no "
			"interrupts\n",
			g->version, (void *)(uptr)g->dist_base);
}

void hal_acpi_devices(const struct hal_acpi *acpi)
{
	const struct acpi_spcr *spcr = acpi->spcr;
	const struct acpi_gic *g = acpi->gic;

	if (acpi->virtio) {
		acpi_virtio_count =
		    acpi->nvirtio < BOARD_VIRTIO_MAX ? acpi->nvirtio : BOARD_VIRTIO_MAX;
		for (int i = 0; i < acpi_virtio_count; i++)
			acpi_virtio[i] = acpi->virtio[i];
	}
	acpi_xhci_count = acpi->nxhci < BOARD_ACPI_XHCI_MAX ? acpi->nxhci : BOARD_ACPI_XHCI_MAX;
	for (int i = 0; acpi->xhci && i < acpi_xhci_count; i++)
		acpi_xhci[i] = acpi->xhci[i];
	if (acpi->mcfg) {
		acpi_pci = *acpi->mcfg;
		have_acpi_pci = true;
	}
	for (int i = 0; acpi->pci_windows && i < acpi->npci_windows; i++)
		pci_add_window(acpi->pci_windows[i].base, acpi->pci_windows[i].size,
			       acpi->pci_windows[i].translation);
	if (acpi->gtdt)
		acpi_timer(acpi->gtdt);
	if (spcr &&
	    (spcr->interface_type == ACPI_SPCR_PL011 || spcr->interface_type == ACPI_SPCR_SBSA) &&
	    spcr->space == ACPI_SPACE_MEMORY && in_mmio(spcr->base, PL011_REG_SIZE)) {
		bool replayed = !serial_on;

		if (!serial_on || console.base != spcr->base) {
			console.base = (uptr)spcr->base;
			pl011_init(&console, CONSOLE_BAUD);
			/* A port first written now gets the report it missed. */
			if (replayed)
				boot_log_replay(serial_out, &console);
			serial_on = true;
		}
		kprintf("Serial: PL011 at %p, GSI %u (SPCR), the console%s\n", (void *)console.base,
			spcr->has_gsiv ? spcr->gsiv : 0,
			replayed ? "; first written now, the report before it replayed" : "");
	} else if (spcr && serial_on) {
		kprintf("Serial: the SPCR's port (type %u at %p) is not usable; keeping the "
			"PL011 at %p\n",
			spcr->interface_type, (void *)(uptr)spcr->base, (void *)console.base);
	} else if (!serial_on) {
		kprintf("Serial: none usable in the SPCR; the screen and a virtio console show "
			"the report\n");
	}
	if (acpi_only) {
		acpi_gic(g);
		return;
	}
	if (!g)
		return;
	gic_reported = true;
	if (gic_version == 3 && (g->version >= 3 || (g->version == 0 && g->redist_base)) &&
	    in_mmio(g->dist_base, GICD_REG_SIZE) && in_mmio(g->redist_base, GICR_REG_SIZE)) {
		if (gic3.dist_base != g->dist_base || gic3.redist_base != g->redist_base) {
			gic3.dist_base = (uptr)g->dist_base;
			gic3.redist_base = (uptr)g->redist_base;
			if (!gicv3_init(&gic3))
				gic_version = 0;
		}
		kprintf("GIC:    v3, distributor at %p, redistributors at %p, %u CPU%s (MADT)\n",
			(void *)gic3.dist_base, (void *)gic3.redist_base, g->cpus,
			g->cpus == 1 ? "" : "s");
		return;
	}
	/* Version 0: unspecified; without redistributors that is a GICv2 here. */
	if (gic_version == 2 && (g->version == 2 || (g->version == 0 && !g->redist_base)) &&
	    in_mmio(g->dist_base, GICD_REG_SIZE) && in_mmio(g->cpu_base, GICC_REG_SIZE)) {
		if (gic.dist_base != g->dist_base || gic.cpu_base != g->cpu_base) {
			gic.dist_base = (uptr)g->dist_base;
			gic.cpu_base = (uptr)g->cpu_base;
			gicv2_init(&gic);
		}
		kprintf("GIC:    v2, distributor at %p, CPU interface at %p, %u CPU%s (MADT)\n",
			(void *)gic.dist_base, (void *)gic.cpu_base, g->cpus,
			g->cpus == 1 ? "" : "s");
	} else {
		kprintf(
		    "GIC:    the MADT's GIC (version %u at %p) does not match the GICv%u found; "
		    "keeping it\n",
		    g->version, (void *)(uptr)g->dist_base, gic_version);
	}
}

/* The interrupt controller hal_init set up, unless the MADT line already said so. */
static void gic_report(void)
{
	if (gic_reported)
		return;
	if (gic_version == 3)
		kprintf("GIC:    v3, distributor at %p, this core's redistributor at %p\n",
			(void *)gic3.dist_base, (void *)gic3.rd_base);
	else if (gic_version == 2)
		kprintf("GIC:    v2, distributor at %p, CPU interface at %p\n",
			(void *)gic.dist_base, (void *)gic.cpu_base);
	else
		kprintf("GIC:    none set up (no redistributor for this core): no interrupts\n");
}

/*
 * PCI Express: QEMU virt's generic host bridge, whose configuration space (ECAM) the
 * device tree's "pci-host-ecam-generic" node or the ACPI MCFG names. It lies in the
 * device window (below RAM) or above RAM (QEMU's high ECAM); a bus outside the window
 * is mapped as device memory when scanned, and never over RAM or anything else mapped.
 */
#define PCI_ECAM_BUS_SHIFT 20 /* 1 MiB of configuration space per bus (PCIe 6.0, 7.2.2) */
#define PCI_ECAM_BUSES	   256u
#define PCI_DT_RANGES_MAX  8 /* host bridge windows read from the device tree */

static struct pci_dev pci_devs[PCI_MAX_DEVICES];
static int pci_count;

/* Ranges pci_map has mapped, so a second request for one (the assignment, then the
 * scan) succeeds without mapping it twice. */
#define PCI_MAPPED_MAX 64

static struct {
	u64 addr, size;
} pci_mapped[PCI_MAPPED_MAX];
static int pci_mapped_count;

static bool pci_map(u64 addr, u64 size)
{
	if (in_mmio(addr, size))
		return true;
	for (int i = 0; i < pci_mapped_count; i++)
		if (pci_mapped[i].addr == addr && pci_mapped[i].size == size)
			return true;
	if (pci_mapped_count == PCI_MAPPED_MAX || mem_in_ram(addr, 1) ||
	    mem_in_ram(addr + size - 1, 1) || !vm_map_device((uptr)addr, (usize)size))
		return false;
	pci_mapped[pci_mapped_count].addr = addr;
	pci_mapped[pci_mapped_count].size = size;
	pci_mapped_count++;
	return true;
}

/*
 * Number the buses and place the BARs in the device tree's 32-bit memory window: the
 * one non-prefetchable window whose PCI addresses are the CPU's, inside the device
 * window the kernel maps. False (reported) if there is none or it is too small.
 */
/*
 * Map a device's BAR for its driver: only inside one of the host bridge's memory
 * windows, so a device (or firmware) cannot point a driver at RAM, the kernel or another
 * device's registers. With the windows unknown, only pci_map's checks apply (reported).
 */
static bool pci_map_bar(u64 addr, u64 size)
{
	bool inside = pci_window_count < 0;

	for (int i = 0; i < pci_window_count && !inside; i++)
		inside = addr >= pci_windows[i].base && size <= pci_windows[i].size &&
			 addr - pci_windows[i].base <= pci_windows[i].size - size;
	if (!inside) {
		kprintf("PCI:    BAR %p (%lu bytes) outside the host bridge's windows, refused\n",
			(void *)addr, (unsigned long)size);
		return false;
	}
	return pci_map(addr, size);
}

/* The memory windows of the device tree's host bridge, where PCI and CPU addresses match. */
static void pci_windows_from_dt(const struct fdt_device *host)
{
	struct fdt_pci_range w[PCI_DT_RANGES_MAX];
	int n = fdt_pci_ranges(host, w, PCI_DT_RANGES_MAX);

	if (n > PCI_DT_RANGES_MAX)
		n = PCI_DT_RANGES_MAX;
	for (int i = 0; i < n; i++)
		if (w[i].space == FDT_PCI_SPACE_MEM32 || w[i].space == FDT_PCI_SPACE_MEM64)
			pci_add_window(w[i].pci_addr, w[i].size, w[i].cpu_addr - w[i].pci_addr);
}

static bool pci_assign_from_dt(const struct fdt_device *host, const struct pci_ecam *ecam)
{
	struct fdt_pci_range w[PCI_DT_RANGES_MAX];
	int n = fdt_pci_ranges(host, w, PCI_DT_RANGES_MAX);
	const struct fdt_pci_range *mem = NULL;
	const char *why;

	for (int i = 0; i < n && i < PCI_DT_RANGES_MAX; i++)
		if (w[i].space == FDT_PCI_SPACE_MEM32 && !w[i].prefetch &&
		    w[i].pci_addr == w[i].cpu_addr && in_mmio(w[i].cpu_addr, w[i].size))
			mem = &w[i];
	if (!mem) {
		kprintf("PCI:    no 32-bit memory window in the device tree; no PCI devices\n");
		return false;
	}
	int buses = pci_assign(ecam, mem->cpu_addr, mem->size, &why);

	if (buses < 0) {
		kprintf("PCI:    cannot set up the devices (%s); no PCI devices\n", why);
		return false;
	}
	kprintf("PCI:    set up without firmware: %d bridge bus%s, memory window %p, %lu MiB\n",
		buses, buses == 1 ? "" : "es", (void *)mem->cpu_addr,
		(unsigned long)(mem->size >> 20));
	return true;
}

static void pci_init(uptr dtb)
{
	struct pci_ecam ecam = {.map = pci_map};
	const char *from = "";

	if (dtb) {
		struct fdt_device host;
		int n = fdt_find_compatible((const void *)dtb, "pci-host-ecam-generic", &host, 1);

		if (n <= 0) {
			kprintf("PCI:    none in the device tree\n");
			return;
		}
		/* The binding's bus range is 0-255 unless narrower; the "reg" covers 1 MiB per
		 * bus, so the range is taken from its size. */
		u64 buses = host.size >> PCI_ECAM_BUS_SHIFT;

		if (buses == 0) {
			kprintf("PCI:    configuration space too small, not used\n");
			return;
		}
		ecam.base = host.base;
		ecam.bus_start = 0;
		ecam.bus_end = (u8)((buses > PCI_ECAM_BUSES ? PCI_ECAM_BUSES : buses) - 1);
		pci_windows_from_dt(&host);
		/* Started without firmware (no UEFI): nobody numbered the buses or placed the
		 * BARs, so the kernel does, in the host bridge's 32-bit memory window. */
		if (!mem_boot_info() && !pci_assign_from_dt(&host, &ecam))
			return;
	} else if (have_acpi_pci) {
		ecam.base = acpi_pci.base;
		ecam.bus_start = acpi_pci.bus_start;
		ecam.bus_end = acpi_pci.bus_end;
		from = " (MCFG)";
	} else {
		kprintf("PCI:    none named by the firmware\n");
		return;
	}

	int n = pci_scan(&ecam, pci_devs, PCI_MAX_DEVICES);

	if (n < 0) {
		kprintf("PCI:    cannot map the configuration space at %p; no PCI devices\n",
			(void *)ecam.base);
		return;
	}
	kprintf("PCI:    %d device%s, configuration space at %p, buses %u-%u%s\n", n,
		n == 1 ? "" : "s", (void *)ecam.base, ecam.bus_start, ecam.bus_end, from);
	pci_count = n;
	if (pci_window_count < 0) {
		kprintf("PCI:    host bridge windows unknown: BARs checked only against RAM\n");
	} else {
		kprintf("PCI:    %d memory window%s:", pci_window_count,
			pci_window_count == 1 ? "" : "s");
		for (int i = 0; i < pci_window_count; i++)
			kprintf(" %p %lu MiB", (void *)pci_windows[i].base,
				(unsigned long)(pci_windows[i].size >> 20));
		kprintf("\n");
	}
}

/*
 * virtio over PCI (the PC's transport, drivers/virtio_pci/): a disk if no virtio-mmio
 * one was found, and a keyboard, polled on every tick. Their registers lie in the BARs
 * the firmware assigned, mapped through pci_map (above RAM, never over it).
 */
static struct virtio_input pci_keyboard;
static struct nvme_disk nvme;			/* an NVMe SSD, when no virtio disk was found */
static struct ahci_disk sata;			/* a SATA disk, the same */
static const char *pci_driver[PCI_MAX_DEVICES]; /* the driver using each device */

/* A USB (xHCI) controller: its keyboards and mice, polled on every tick, and a USB
 * stick as the disk when no other disk was found. */
static struct xhci usb;
static bool have_usb, have_pci_keyboard;
static bool have_rng;

/* Random bits asked from a virtio entropy device: as much as the generator needs. */
#define RNG_SEED_BYTES (RANDOM_STRONG_BITS / 8)

/*
 * Seed the random generator from a virtio entropy device, once. Virtual machines on
 * processors without a random number instruction (Apple's, under UTM or Parallels)
 * have no other strong source. The host supplies the bytes; a guest cannot check
 * them, but the host already sees all of the guest's memory, so trusting it adds
 * nothing an attacker on the host would not have.
 */
static bool rng_seed(const struct pci_dev *p)
{
	u8 seed[RNG_SEED_BYTES];
	const char *why;
	int n = virtio_pci_rng_read(p, pci_map_bar, seed, sizeof(seed), &why);

	if (n > 0)
		random_add(seed, (usize)n, (u32)n * 8);
	for (usize i = 0; i < sizeof(seed); i++)
		((volatile u8 *)seed)[i] = 0;
	if (n <= 0) {
		kprintf("Random: virtio entropy device %02x:%02x.%u not used (%s)\n", p->bus,
			p->dev, p->func, why);
		return false;
	}
	kprintf("Random: %d bits from virtio-rng at %02x:%02x.%u, keys %s\n", n * 8, p->bus, p->dev,
		p->func, random_strong() ? "allowed" : "still refused");
	return true;
}
static struct xhci_device *stick;

static int stick_read(void *ctx, u64 sector, void *buf, u32 count)
{
	(void)ctx;
	return xhci_msc_read(&usb, stick, sector, buf, count);
}

static int stick_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1; /* read-only */
}

static struct block_dev stick_dev = {
    .name = "usb0",
    .read_only = true,
    .read = stick_read,
    .write = stick_write,
};

static void pci_poll(void)
{
	if (have_pci_keyboard)
		virtio_input_poll(&pci_keyboard);
	if (have_usb)
		xhci_poll(&usb);
}

static const char *usb_speed(enum xhci_speed sp)
{
	return sp == XHCI_SPEED_LOW    ? "low"
	       : sp == XHCI_SPEED_FULL ? "full"
	       : sp == XHCI_SPEED_HIGH ? "high"
				       : "super";
}

/* Take over the xHCI controller p, set up its devices and report them. */
/* The xHCI controller just set up (usb): its devices found, listed and used. It is the
 * PCI device p, or (p NULL) the ACPI one at acpi_base. */
static void usb_start(const struct pci_dev *p, u64 acpi_base)
{
	have_usb = true;

	u32 found = xhci_enumerate(&usb), connected = 0;

	for (u32 port = 1; port <= usb.max_ports; port++)
		connected += xhci_port_speed(&usb, port) != XHCI_SPEED_NONE;
	kprintf("USB:    xHCI %x.%x at ", usb.version >> 8, (usb.version >> 4) & 0xfu);
	if (p)
		kprintf("%02x:%02x.%u", p->bus, p->dev, p->func);
	else
		kprintf("%p (ACPI)", (void *)(uptr)acpi_base);
	kprintf(", %u ports, %u slots; %u of %u devices set up\n", usb.max_ports, usb.max_slots,
		found, connected);
	for (u32 k = 0; k < found; k++) {
		struct xhci_device *d = &usb.devices[k];

		kprintf("USB:    port %u, %s speed: %04x:%04x%s\n", d->port, usb_speed(d->speed),
			d->vendor, d->product,
			d->keyboard  ? ", keyboard"
			: d->mouse   ? ", mouse"
			: d->tablet  ? ", tablet"
			: d->storage ? ", storage"
				     : "");
		if (d->keyboard)
			have_keyboard = true;
		if (d->storage && !have_disk) {
			stick = d;
			have_disk = true;
			stick_dev.sectors = d->msc_blocks;
			stick_dev.sector_size = d->msc_block_size;
			block_register(&stick_dev);
			kprintf("Disk:   usb0: \"%s %s\", %lu MiB in %u-byte blocks, read-only\n",
				d->msc_id.vendor, d->msc_id.product,
				(unsigned long)(d->msc_blocks * d->msc_block_size >> 20),
				d->msc_block_size);
		}
	}
}

static void usb_init(const struct pci_dev *p)
{
	const char *why;

	if (xhci_probe(p, pci_map_bar, &usb, &why) != 0) {
		kprintf("USB:    xHCI controller %02x:%02x.%u cannot be used (%s)\n", p->bus,
			p->dev, p->func, why);
		return;
	}
	usb_start(p, 0);
}

/* Registers ACPI names are used only inside the device window the MMU maps. */
static bool acpi_map(u64 addr, u64 size)
{
	return in_mmio(addr, size);
}

/*
 * Without a PCI one: the first xHCI controller ACPI names (PNP0D10), as on ARM laptops,
 * whose USB controllers are not on PCI. Its interrupt is not used: the driver polls.
 */
static void usb_init_acpi(void)
{
	for (int i = 0; i < acpi_xhci_count && !have_usb; i++) {
		const struct aml_mmio_device *a = &acpi_xhci[i];
		const char *why;

		/* The kernel has no cache maintenance for DMA: only a controller whose
		 * _CCA says its DMA is coherent may be used. Arm platforms must give every
		 * DMA-capable device a _CCA (ACPI 6.5, 6.2.17), so none means no. */
		if (!a->has_cca || !a->coherent) {
			kprintf("USB:    xHCI controller at %p (ACPI) not used (%s)\n",
				(void *)(uptr)a->base,
				a->has_cca ? "its DMA is not cache-coherent (_CCA 0)" : "no _CCA");
			continue;
		}
		if (xhci_probe_mmio(a->base, a->size, acpi_map, &usb, &why) != 0) {
			kprintf("USB:    xHCI controller at %p (ACPI) cannot be used (%s)\n",
				(void *)(uptr)a->base, why);
			continue;
		}
		usb_start(NULL, a->base);
	}
}

#if defined(KERNEL_TEST_XHCI_ACPI)
/* QEMU's qemu-xhci register block (its BAR 0). */
#define TEST_XHCI_REG_SIZE    0x4000u
#define PCI_CMD_MEMORY_MASTER 0x6u /* memory decoding and bus mastering (PCI 3.0, 6.2.2) */

/* Enable the PCI controller p and list its registers as an ACPI xHCI would be. */
static bool xhci_as_acpi(const struct pci_dev *p)
{
	u32 lo = pci_read32(p, 0x10), hi = (lo & 0x6u) == 0x4u ? pci_read32(p, 0x14) : 0;
	u64 base = ((u64)hi << 32) | (lo & ~0xfu);

	if (base == 0 || acpi_xhci_count + 2 > BOARD_ACPI_XHCI_MAX)
		return false;
	pci_write32(p, 0x04, (pci_read32(p, 0x04) & 0xffffu) | PCI_CMD_MEMORY_MASTER);
	/* First as a device without a _CCA, which must be refused; then as QEMU names its
	 * devices, Name (_CCA, One), PCI being cache-coherent. */
	acpi_xhci[acpi_xhci_count++] =
	    (struct aml_mmio_device){.base = base, .size = TEST_XHCI_REG_SIZE};
	acpi_xhci[acpi_xhci_count++] = (struct aml_mmio_device){
	    .base = base, .size = TEST_XHCI_REG_SIZE, .has_cca = true, .coherent = true};
	return true;
}
#endif

static void pci_drivers(void)
{
	for (int i = 0; i < pci_count; i++) {
		const struct pci_dev *p = &pci_devs[i];
		const char *why;

		if (!have_disk && virtio_pci_is_blk(p)) {
			if (virtio_pci_blk_probe(p, pci_map_bar, &disk, &why) != 0) {
				kprintf("Disk:   virtio disk %02x:%02x.%u cannot be used (%s)\n",
					p->bus, p->dev, p->func, why);
				continue;
			}
			have_disk = true;
			pci_driver[i] = "virtio-blk";
			disk_dev.sectors = disk.sectors;
			disk_dev.read_only = disk.read_only;
			block_register(&disk_dev);
			kprintf("Disk:   virtio block device at %02x:%02x.%u, %lu sectors (%lu "
				"KiB)%s\n",
				p->bus, p->dev, p->func, (unsigned long)disk.sectors,
				(unsigned long)(disk.sectors * VIRTIO_BLK_SECTOR_SIZE / 1024),
				disk.read_only ? ", read-only" : "");
		} else if (!have_disk && p->class_code == PCI_CLASS_STORAGE &&
			   p->subclass == PCI_SUBCLASS_NVME && p->prog_if == PCI_PROGIF_NVME) {
			if (nvme_probe(p, pci_map_bar, &nvme, &why) != 0) {
				kprintf(
				    "Disk:   NVMe controller %02x:%02x.%u cannot be used (%s)\n",
				    p->bus, p->dev, p->func, why);
				continue;
			}
			have_disk = true;
			pci_driver[i] = "nvme";
			block_register(&nvme.blk);
			kprintf("Disk:   %s: \"%s\", %lu MiB in namespace %u, %u-byte sectors, "
				"read-only\n",
				nvme.name, nvme.model,
				(unsigned long)(nvme.sectors / (1024 * 1024 / nvme.sector_size)),
				nvme.nsid, nvme.sector_size);
		} else if (!have_disk && p->class_code == PCI_CLASS_STORAGE &&
			   p->subclass == PCI_SUBCLASS_SATA && p->prog_if == PCI_PROGIF_AHCI) {
			/* The first disk on the controller (the PC takes them all). */
			if (ahci_probe(p, pci_map_bar, &sata, 1) < 1) {
				kprintf("Disk:   AHCI controller %02x:%02x.%u: no usable disk\n",
					p->bus, p->dev, p->func);
				continue;
			}
			have_disk = true;
			pci_driver[i] = "ahci";
			block_register(&sata.blk);
			kprintf("Disk:   %s: \"%s\", %lu MiB, read-only\n", sata.name, sata.model,
				(unsigned long)(sata.blk.sectors / (1024 * 1024 / 512)));
		} else if (!have_usb && p->class_code == PCI_CLASS_SERIAL_BUS &&
			   p->subclass == PCI_SUBCLASS_USB && p->prog_if == PCI_PROGIF_XHCI) {
#if defined(KERNEL_TEST_XHCI_ACPI)
			/* Self-test: this controller handed to the ACPI path instead, as if
			 * the tables had named its registers (QEMU's AArch64 machine cannot
			 * add ACPI tables). */
			if (xhci_as_acpi(p))
				pci_driver[i] = "xhci, as ACPI";
			continue;
#endif
			usb_init(p);
			if (have_usb)
				pci_driver[i] = "xhci";
		} else if (!vconsole.ready && virtio_pci_is_console(p)) {
			struct virtio_console con;

			if (virtio_pci_console_probe(p, pci_map_bar, &con, &why) != 0) {
				kprintf("Serial: virtio console %02x:%02x.%u not used (%s)\n",
					p->bus, p->dev, p->func, why);
				continue;
			}
			/* The report so far first, then everything from here on. */
			boot_log_replay(vconsole_out, &con);
			vconsole = con;
			pci_driver[i] = "virtio-console";
			kprintf("Serial: virtio console at %02x:%02x.%u, also the console\n",
				p->bus, p->dev, p->func);
		} else if (!have_rng && virtio_pci_is_rng(p)) {
			have_rng = rng_seed(p);
			if (have_rng)
				pci_driver[i] = "virtio-rng";
		} else if (!have_keyboard && virtio_pci_is_input(p)) {
			if (virtio_pci_input_probe(p, pci_map_bar, &pci_keyboard, &why) != 0) {
				kprintf("Keys:   virtio input %02x:%02x.%u not used (%s)\n", p->bus,
					p->dev, p->func, why);
				continue;
			}
			have_keyboard = true;
			have_pci_keyboard = true;
			pci_driver[i] = "virtio-input";
			kprintf("Keys:   virtio keyboard \"%s\" at %02x:%02x.%u, polled\n",
				pci_keyboard.name, p->bus, p->dev, p->func);
		}
	}
	if (!have_usb)
		usb_init_acpi();
	if (have_usb || have_pci_keyboard)
		time_set_poll(pci_poll);
}

/* Every PCI device and what uses it. */
static void pci_report(void)
{
	for (int i = 0; i < pci_count; i++) {
		const struct pci_dev *d = &pci_devs[i];
		const char *use = pci_driver[i]			      ? pci_driver[i]
				  : d->class_code == PCI_CLASS_BRIDGE ? "needs no driver"
								      : "no driver";

		kprintf("PCI:    %02x:%02x.%u %04x:%04x %s, %s%s\n", d->bus, d->dev, d->func,
			d->vendor, d->device, pci_class_name(d), pci_driver[i] ? "driver " : "",
			use);
	}
}

void hal_devices_init(uptr dtb)
{
	struct fdt_device dev[BOARD_VIRTIO_MAX];
	/* The virtio slots: from the device tree, or else from the ACPI tables' DSDT. */
	struct {
		u64 base, size;
		u32 irq;
	} slot[BOARD_VIRTIO_MAX];
	const char *from = "";
	int n = 0;

	gic_report();
	pci_init(dtb);
	if (dtb) {
		n = fdt_find_compatible((const void *)dtb, "virtio,mmio", dev, BOARD_VIRTIO_MAX);
		if (n < 0) {
			kprintf("virtio: Device Tree unreadable, no devices\n");
			return;
		}
		if (n > BOARD_VIRTIO_MAX)
			n = BOARD_VIRTIO_MAX;
		for (int i = 0; i < n; i++) {
			slot[i].base = dev[i].base;
			slot[i].size = dev[i].size;
			slot[i].irq = dt_irq(&dev[i]);
		}
	} else if (acpi_virtio_count >= 0) {
		n = acpi_virtio_count;
		for (int i = 0; i < n; i++) {
			slot[i].base = acpi_virtio[i].base;
			slot[i].size = acpi_virtio[i].size;
			/* Only an SPI: the GIC routes nothing else to a device. */
			slot[i].irq =
			    acpi_virtio[i].has_irq && acpi_virtio[i].gsiv >= BOARD_GIC_FIRST_SPI
				? acpi_virtio[i].gsiv
				: 0;
		}
		from = " (DSDT)";
	}

	int used = 0;

	for (int i = 0; i < n; i++) {
		/* Never touch an address the firmware claims but the MMU does not map. */
		if (!in_mmio(slot[i].base, slot[i].size))
			continue;

		struct virtio_blk blk;
		int id = virtio_mmio_probe((uptr)slot[i].base, slot[i].irq, &blk);

		if (id <= (int)VIRTIO_ID_NONE)
			continue;
		used++;
		if (id == (int)VIRTIO_ID_BLOCK && !have_disk) {
			disk = blk;
			have_disk = true;
			disk_dev.sectors = disk.sectors;
			disk_dev.read_only = disk.read_only;
			block_register(&disk_dev);
			kprintf(
			    "Disk:   virtio block device at %p, irq %u, %lu sectors (%lu KiB)%s\n",
			    (void *)disk.base, disk.irq, (unsigned long)disk.sectors,
			    (unsigned long)(disk.sectors * VIRTIO_BLK_SECTOR_SIZE / 1024),
			    disk.read_only ? ", read-only" : "");
		}
		if (id == (int)VIRTIO_ID_INPUT && !have_keyboard &&
		    virtio_input_probe((uptr)slot[i].base, slot[i].irq, &keyboard)) {
			have_keyboard = true;
			kprintf("Keys:   %s at %p, irq %u\n", keyboard.name, (void *)keyboard.base,
				keyboard.irq);
		}
	}
	kprintf("virtio: %d slots, %d in use%s\n", n, used, from);
	pci_drivers();
	pci_report();
	if (!have_disk)
		kprintf("Disk:   none\n");
	if (!have_keyboard)
		kprintf("Keys:   no keyboard\n");
	screen_init(dtb);
}

/* Not yet on this board (PSCI SYSTEM_OFF and SYSTEM_RESET later): the shell says so. */
void hal_poweroff(void)
{
}

void hal_reboot(void)
{
}

const char *hal_board_name(void)
{
	return BOARD_NAME;
}

void hal_irq_enable(u32 irq)
{
	if (gic_version == 3)
		gicv3_enable(&gic3, irq);
	else if (gic_version == 2)
		gicv2_enable(&gic, irq);
}

void hal_irq_disable(u32 irq)
{
	if (gic_version == 3)
		gicv3_disable(&gic3, irq);
	else if (gic_version == 2)
		gicv2_disable(&gic, irq);
}

int hal_irq_claim(u32 *token)
{
	if (gic_version == 3) {
		u32 intid = gicv3_ack();

		if (intid >= GICV3_SPECIAL_FIRST)
			return -1;
		*token = intid;
		return (int)intid;
	}
	if (gic_version != 2)
		return -1;

	u32 iar = gicv2_ack(&gic);
	u32 irq = gicv2_iar_irq(iar);

	if (irq == GICV2_SPURIOUS_ID)
		return -1;
	*token = iar;
	return (int)irq;
}

void hal_irq_complete(u32 token)
{
	if (gic_version == 3)
		gicv3_eoi(token);
	else if (gic_version == 2)
		gicv2_eoi(&gic, token);
}

void hal_irq_raise(u32 irq)
{
	if (gic_version == 3) {
		if (irq < GICV2_NUM_SGIS)
			gicv3_send_sgi_self(irq);
		else
			gicv3_set_pending(&gic3, irq);
		return;
	}
	if (gic_version != 2)
		return;
	if (irq < GICV2_NUM_SGIS)
		gicv2_send_sgi_self(&gic, irq);
	else
		gicv2_set_pending(&gic, irq);
}

u32 hal_irq_count(void)
{
	if (gic_version == 3)
		return gicv3_num_irqs(&gic3);
	return gic_version == 2 ? gicv2_num_irqs(&gic) : 0;
}

u32 hal_timer_irq(void)
{
	return timer_irq;
}

void hal_timer_start(u32 hz)
{
	arm_gtimer_start(hz);
}

void hal_timer_ack(void)
{
	arm_gtimer_rearm();
}

u64 hal_counter(void)
{
	return arm_gtimer_count();
}

u64 hal_counter_freq(void)
{
	return arm_gtimer_freq();
}
