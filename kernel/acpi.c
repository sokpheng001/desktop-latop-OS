/*
 * Project: Wyrm OS
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * ACPI tables on 64-bit ARM machines with UEFI firmware (ACPI Specification 6.5,
 * chapter 5), read through lib/acpi.c. The firmware places them in RAM (ACPI reclaim or
 * NVS memory in the UEFI memory map), which the kernel maps; a table outside RAM would
 * be unmapped, so it is refused before it is read. The board is then given the serial
 * port (SPCR), the interrupt controller (MADT), the timer (GTDT), the virtio-mmio
 * devices in the DSDT they name, the PCI Express configuration space (MCFG) and the PCI
 * host bridge's memory windows (its _CRS in the DSDT).
 */

#include "acpi.h"
#include "hal.h"
#include "lib/acpi.h"
#include "lib/aml.h"
#include "lib/kprintf.h"
#include "mem.h"

/* Most virtio-mmio devices read from the DSDT (QEMU virt has 32 slots). */
#define ACPI_VIRTIO_MAX 32u

/* Most PCI host bridge memory windows read from the DSDT. */
#define ACPI_PCI_WINDOWS_MAX 8u
/* USB controllers named by ACPI (generic xHCI ID PNP0D10), as ARM laptops have. */
#define ACPI_XHCI_MAX	     4u

/* Most table signatures listed on the report line. */
#define ACPI_REPORT_MAX 16u

static struct acpi_root root;

static bool in_ram(u64 addr, u64 len)
{
	return mem_in_ram(addr, len);
}

/*
 * The devices whose _HID or _CID is id, from the DSDT and then every SSDT (firmware
 * may define them in either); up to max stored in out. Returns how many were found.
 */
static int find_devices(const struct acpi_root *root, const struct acpi_sdt_header *dsdt,
			const char *id, struct aml_mmio_device *out, int max)
{
	int n = 0;
	u32 at = 0;
	const struct acpi_sdt_header *t = dsdt ? dsdt : acpi_next_ssdt(root, &at);

	while (t) {
		int room = n < max ? max - n : 0;

		n += aml_find_mmio_devices((const u8 *)t + sizeof(*t), t->length - (u32)sizeof(*t),
					   id, out + (max - room), room);
		t = acpi_next_ssdt(root, &at);
	}
	return n;
}

bool acpi_tables_init(void)
{
	const struct boot_info *bi = mem_boot_info();
	const char *why;

	if (!bi || !bi->acpi_rsdp)
		return false;
	if (!acpi_root_init(bi->acpi_rsdp, in_ram, &root, &why)) {
		kprintf("ACPI:   not used (%s)\n", why);
		return false;
	}
	kprintf("ACPI:   revision %u, OEM %s, %u tables:", root.revision, root.oem_id, root.count);
	for (u32 i = 0; i < root.count && i < ACPI_REPORT_MAX; i++) {
		const struct acpi_sdt_header *t = acpi_table(&root, i);
		char sig[5] = {0};

		if (!t) {
			kprintf(" (bad)");
			continue;
		}
		for (int k = 0; k < 4; k++)
			sig[k] = (t->signature[k] >= 0x20 && t->signature[k] < 0x7f)
				     ? t->signature[k]
				     : '?';
		kprintf(" %s", sig);
	}
	kprintf(root.count > ACPI_REPORT_MAX ? " ...\n" : "\n");

	/* The serial port, the interrupt controller and the timer, for the board to use. */
	const struct acpi_sdt_header *t = acpi_find(&root, "SPCR", ACPI_SPCR_MIN_LENGTH);
	const struct acpi_sdt_header *madt = acpi_find(&root, "APIC", ACPI_MADT_MIN_LENGTH);
	struct acpi_spcr spcr;
	struct acpi_gic gic;
	bool have_spcr = t && acpi_spcr(t, &spcr);
	bool have_gic = madt && acpi_madt_gic(madt, &gic);

	const struct acpi_sdt_header *gt = acpi_find(&root, "GTDT", ACPI_GTDT_MIN_LENGTH);
	struct acpi_gtdt gtdt;
	bool have_gtdt = gt && acpi_gtdt(gt, &gtdt);

	const struct acpi_sdt_header *mc = acpi_find(&root, "MCFG", ACPI_MCFG_MIN_LENGTH);
	struct acpi_mcfg mcfg;
	bool have_mcfg = mc && acpi_mcfg(mc, &mcfg);

	if (mc && !have_mcfg)
		kprintf("PCI:    the MCFG names no usable configuration space for segment 0\n");
	if (madt && !have_gic)
		kprintf("GIC:    the MADT names no distributor or no enabled CPU\n");
	/* virtio-mmio devices, as QEMU's virt machine lists them (_HID "LNRO0005"). */
	static struct aml_mmio_device virtio[ACPI_VIRTIO_MAX];
	const struct acpi_sdt_header *dsdt = acpi_dsdt(&root);
	int nvirtio = find_devices(&root, dsdt, "LNRO0005", virtio, (int)ACPI_VIRTIO_MAX);
	static struct aml_mmio_device xhci[ACPI_XHCI_MAX];
	int nxhci = find_devices(&root, dsdt, "PNP0D10", xhci, (int)ACPI_XHCI_MAX);
	static struct aml_window windows[ACPI_PCI_WINDOWS_MAX];
	int nwin = dsdt ? aml_find_pci_windows((const u8 *)dsdt + sizeof(*dsdt),
					       dsdt->length - (u32)sizeof(*dsdt), windows,
					       ACPI_PCI_WINDOWS_MAX)
			: 0;
	struct hal_acpi acpi = {
	    .spcr = have_spcr ? &spcr : NULL,
	    .gic = have_gic ? &gic : NULL,
	    .gtdt = have_gtdt ? &gtdt : NULL,
	    .virtio = dsdt ? virtio : NULL,
	    .nvirtio = nvirtio < (int)ACPI_VIRTIO_MAX ? nvirtio : (int)ACPI_VIRTIO_MAX,
	    .mcfg = have_mcfg ? &mcfg : NULL,
	    .pci_windows = windows,
	    .npci_windows = nwin < (int)ACPI_PCI_WINDOWS_MAX ? nwin : (int)ACPI_PCI_WINDOWS_MAX,
	    .xhci = xhci,
	    .nxhci = nxhci < (int)ACPI_XHCI_MAX ? nxhci : (int)ACPI_XHCI_MAX,
	};

	if (!dsdt)
		kprintf("ACPI:   no usable DSDT\n");
	hal_acpi_devices(&acpi);
	return true;
}
