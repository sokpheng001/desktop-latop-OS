/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * First C code of the x86_64 kernel: installs its own CPU tables, checks what the UEFI
 * loader handed over, reports it on COM1 and the screen through the console, starts the
 * page allocator over the usable RAM, its own page tables, the heap, the screen console,
 * the interrupt controllers, the timer and the keyboard, and idles.
 */

#include "file.h"
#include "boot_info.h"
#include "arch/x86_64/acpi.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/io.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/mem.h"
#include "arch/x86_64/pc_irq.h"
#include "arch.h"
#include "compiler.h"
#include "console.h"
#include "fb.h"
#include "fbcon.h"
#include "fs/fat32.h"
#include "gpt.h"
#include "hal.h"
#include "hardening.h"
#include "heap.h"
#include "irq.h"
#include "random.h"
#include "block.h"
#include "drivers/ahci.h"
#include "drivers/nvme.h"
#include "drivers/virtio.h"
#include "drivers/virtio_pci.h"
#include "drivers/xhci.h"
#include "drivers/i8042.h"
#include "drivers/pci.h"
#include "drivers/uart16550.h"
#include "exec.h"
#include "lib/hypervisor.h"
#include "lib/kprintf.h"
#include "lib/string.h"
#include "perm.h"
#include "pmm.h"
#include "pointer.h"
#include "selftest.h"
#include "shell.h"
#include "thread.h"
#include "time.h"
#include "user.h"
#include "version.h"

#define COM1 UART16550_COM1

static const char *const region_names[] = {
    [BOOT_MEM_USABLE] = "usable",
    [BOOT_MEM_LOADER] = "kernel and loader",
    [BOOT_MEM_ACPI_RECLAIM] = "ACPI tables",
    [BOOT_MEM_ACPI_NVS] = "ACPI firmware",
    [BOOT_MEM_RESERVED] = "reserved",
};

#if defined(KERNEL_TEST_RODATA)
/* A kernel constant: mapped read-only, so writing it must fault. */
static const u32 selftest_const = 1;
#endif
#if defined(KERNEL_TEST_NX)
/* A RET instruction (0xc3) in writable data, which must never run. */
static u8 selftest_code[1] = {0xc3};
#endif
#if defined(KERNEL_TEST_GUARD)
extern char boot_stack_bottom[];
#endif
#if defined(KERNEL_TEST_IRQ)
/* A free vector for the test's own interrupt, and one no handler is registered for. */
#define SELFTEST_VEC	       0x40u
#define SELFTEST_VEC_NOHANDLER 0xd0u
#define SELFTEST_QUIET_TICKS   5u
#define SELFTEST_IRQ_TRIES     1000

static volatile u32 irq_seen;

static void selftest_irq_handler(u32 irq, void *ctx)
{
	(void)ctx;
	irq_seen = irq + 1;
}
#endif
#if defined(KERNEL_TEST_IOAPIC)
/* 8254 channel 0 in mode 2 (rate generator) at about 1 kHz: ISA IRQ 0. */
#define SELFTEST_PIT_CH0      0x40
#define SELFTEST_PIT_CMD      0x43
#define SELFTEST_PIT_RATE     0x34 /* channel 0, low then high byte, mode 2, binary */
#define SELFTEST_PIT_COUNT    1193u
#define SELFTEST_IOAPIC_IRQS  20u
#define SELFTEST_IOAPIC_TICKS 50u

static volatile u32 isa0_seen;

static void selftest_isa0(u32 irq, void *ctx)
{
	(void)irq;
	(void)ctx;
	isa0_seen++;
}
#endif
#if defined(KERNEL_TEST_TIMER)
#define SELFTEST_TICKS	       50u
#define SELFTEST_TOLERANCE_PCT 10u
#endif

static void keyboard_irq(u32 irq, void *ctx)
{
	(void)irq;
	(void)ctx;
	i8042_irq();
}

/* The PS/2 keyboard on ISA IRQ 1, through the I/O APIC. */
static void keyboard_init(void)
{
	u32 vec = pc_isa_irq(1);

	if (!vec) {
		kprintf("Keys:   no device interrupts; keyboard off\n");
		return;
	}
	unsigned long flags = arch_irq_save();
	bool ok = i8042_init();

	if (ok)
		irq_register(vec, keyboard_irq, NULL);
	arch_irq_restore(flags);
	if (ok)
		kprintf("Keys:   PS/2 keyboard (i8042) on ISA IRQ 1, vector %u\n", vec);
	else
		kprintf("Keys:   no PS/2 keyboard controller\n");
}

/*
 * The framebuffer UEFI set up becomes the console's screen. The console draws 32-bit
 * 0x00RRGGBB pixels, which is the XRGB layout; the rarer XBGR one is not supported yet.
 */
static void screen_init(const struct boot_info *bi)
{
	static struct fb screen;

	pointer_init(bi->fb.width, bi->fb.height); /* the pointer moves over the screen */
	if (bi->fb.format != BOOT_FB_XRGB8888) {
		kprintf("Console: no screen in a supported pixel format; serial only\n");
		return;
	}
	screen = (struct fb){.base = (uptr)bi->fb.base,
			     .width = bi->fb.width,
			     .height = bi->fb.height,
			     .stride = bi->fb.stride};
	fb_register(&screen);
	if (console_attach_screen(&screen))
		kprintf("Console: %ux%u characters on the screen\n", screen.width / FBCON_CELL_W,
			screen.height / FBCON_CELL_H);
	else
		kprintf("Console: cannot use the screen\n");
}

/* Local APIC and its timer, the I/O APICs from the ACPI tables, and the 100 Hz tick
 * through the portable kernel's time code. */
static void pci_init(const struct acpi_info *acpi);

/*
 * Which hypervisor, if any, the PC runs under, so testers' reports say where they ran.
 * Leaf 1 ECX bit 31 is reserved for hypervisors to set (Intel SDM Vol. 2A, CPUID: "not
 * used", always 0 on real processors); leaf 0x40000000 then gives the highest hypervisor
 * leaf in EAX and the vendor signature in EBX, ECX, EDX.
 */
#define CPUID1_ECX_HYPERVISOR (1u << 31)
#define CPUID_HYPERVISOR      0x40000000u

static void hypervisor_report(void)
{
	u32 a = 1, b, c = 0, d;

	__asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
	if (!(c & CPUID1_ECX_HYPERVISOR)) {
		kprintf("VM:     no hypervisor reported (a real PC, or a hidden hypervisor)\n");
		return;
	}
	a = CPUID_HYPERVISOR;
	c = 0;
	__asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
	if (a < CPUID_HYPERVISOR) {
		kprintf("VM:     in a virtual machine; the hypervisor gives no name\n");
		return;
	}
	u8 sig[HYPERVISOR_SIG_LEN];
	char shown[HYPERVISOR_SIG_LEN + 1];
	const u32 regs[3] = {b, c, d};

	for (int r = 0; r < 3; r++)
		for (int i = 0; i < 4; i++)
			sig[r * 4 + i] = (u8)(regs[r] >> (8 * i));
	const char *name = hypervisor_name(sig, shown);

	kprintf("VM:     %s (signature \"%s\")\n", name ? name : "unknown hypervisor", shown);
}

/* How poweroff and reboot will work here, so testers can report machines without it. */
static void power_report(const struct acpi_power *pw)
{
	kprintf("Power:  ");
	if (!pw->s5_known)
		kprintf("no \\_S5 in the DSDT, poweroff unavailable");
	else if (pw->reduced)
		kprintf("off by the sleep control register (S5 type %u)", pw->slp_typ_a);
	else if (pw->pm1a_cnt)
		kprintf("off by PM1 control at port 0x%x (S5 type %u/%u)", pw->pm1a_cnt,
			pw->slp_typ_a, pw->slp_typ_b);
	else
		kprintf("no PM1 control block, poweroff unavailable");
	if (pw->reset_known)
		kprintf("; restart by the reset register (%s 0x%lx, value 0x%x)\n",
			pw->reset_space == ACPI_SPACE_IO ? "port" : "memory",
			(unsigned long)pw->reset_addr, pw->reset_value);
	else
		kprintf("; restart by the keyboard controller\n");
}

static void interrupts_init(const struct boot_info *bi)
{
	if (!lapic_init()) {
		kprintf("APIC:   no local APIC, halting\n");
		arch_halt();
	}
	kprintf("APIC:   local APIC %u, version 0x%x; legacy PIC masked\n", lapic_id(),
		lapic_version() & 0xffu);
	if (!lapic_timer_hz()) {
		kprintf("Timer:  cannot measure the APIC timer (no 8254), halting\n");
		arch_halt();
	}
	static struct acpi_info acpi;
	const char *why = "";

	if (acpi_init(bi->acpi_rsdp, &acpi, &why)) {
		kprintf("ACPI:   revision %u, OEM %s, %u CPU%s%s\n", acpi.revision, acpi.oem_id,
			acpi.cpus, acpi.cpus == 1 ? "" : "s",
			acpi.legacy_pic ? ", legacy PIC present" : "");
		u32 gsis = pc_irq_init(&acpi);

		/* One line per I/O APIC; the last also gives the total (keeps the report short). */
		for (int i = 0; i < acpi.nioapics; i++)
			kprintf("IOAPIC: %u at %p, GSI %u and up%s", acpi.ioapics[i].id,
				(void *)acpi.ioapics[i].address, acpi.ioapics[i].gsi_base,
				i + 1 < acpi.nioapics ? "\n" : "; ");
		if (gsis)
			kprintf("%u device interrupts, all masked until a driver asks\n", gsis);
		else
			kprintf("%snone usable; device interrupts off\n",
				acpi.nioapics ? "" : "IOAPIC: ");
		/* The MADT's ISA overrides on one line: "ISA IRQ 0 -> GSI 2, IRQ 9 level". */
		const char *sep = "        ISA ";
		bool any = false;

		for (u32 n = 0; n < ACPI_ISA_IRQS; n++) {
			if (acpi.isa_gsi[n] == n && !acpi.isa_flags[n])
				continue;
			kprintf("%sIRQ %u", sep, n);
			if (acpi.isa_gsi[n] != n)
				kprintf(" -> GSI %u", acpi.isa_gsi[n]);
			kprintf("%s%s", acpi.isa_flags[n] & ACPI_IRQ_LEVEL ? " level" : "",
				acpi.isa_flags[n] & ACPI_IRQ_ACTIVE_LOW ? " active-low" : "");
			sep = ", ";
			any = true;
		}
		if (any)
			kprintf("\n");
		power_report(&acpi.power);
		pci_init(&acpi);
	} else {
		kprintf("ACPI:   %s; device interrupts off\n", why);
	}
	time_init();
	arch_irq_enable();
	kprintf("Timer:  %u Hz tick, APIC timer %lu kHz, counter (TSC) %lu kHz\n", TIME_TICK_HZ,
		(unsigned long)(lapic_timer_hz() / 1000),
		(unsigned long)(hal_counter_freq() / 1000));
}

/* Find the PCI devices through the configuration space the MCFG names, mapping each
 * bus's configuration space only when it is scanned. */
static struct pci_dev pci_devs[PCI_MAX_DEVICES];
static int pci_count;

/*
 * What each device is used by, for the device report printed once every driver has
 * looked at the devices: testers send the list of devices without a driver.
 */
enum pci_use { PCI_UNUSED, PCI_DRIVER, PCI_FAILED, PCI_BUILT_IN };

static struct {
	enum pci_use use;
	const char *driver; /* driver name, for PCI_DRIVER and PCI_FAILED */
} pci_used[PCI_MAX_DEVICES];

/* Record that driver took p (ok) or could not use it. */
static void pci_claim(const struct pci_dev *p, const char *driver, bool ok)
{
	usize i = (usize)(p - pci_devs);

	if (i >= (usize)pci_count)
		return;
	pci_used[i].use = ok ? PCI_DRIVER : PCI_FAILED;
	pci_used[i].driver = driver;
}

static void pci_init(const struct acpi_info *acpi)
{
	struct pci_dev *devs = pci_devs;

	if (!acpi->has_pci_ecam) {
		kprintf("PCI:    no configuration space in the ACPI tables; no PCI devices\n");
		return;
	}
	struct pci_ecam ecam = {
	    .base = acpi->pci_ecam,
	    .bus_start = acpi->pci_bus_start,
	    .bus_end = acpi->pci_bus_end,
	    .map = x86_mmu_map_device,
	};
	int n = pci_scan(&ecam, devs, PCI_MAX_DEVICES);

	if (n < 0) {
		kprintf("PCI:    cannot map the configuration space at %p; no PCI devices\n",
			(void *)ecam.base);
		return;
	}
	kprintf("PCI:    %d device%s, configuration space at %p, buses %u-%u\n", n,
		n == 1 ? "" : "s", (void *)ecam.base, ecam.bus_start, ecam.bus_end);
	pci_count = n;
	/* Bridges need no driver: the host bridge and the LPC (ISA) bridge are run by the
	 * firmware, and the scan itself follows PCI-to-PCI bridges. */
	for (int i = 0; i < n; i++)
		if (devs[i].class_code == PCI_CLASS_BRIDGE)
			pci_used[i].use = PCI_BUILT_IN;
}

/*
 * The device report: every PCI device with what uses it, then how many have no driver.
 * Printed after the drivers have run, so a tester's boot screen shows the missing
 * hardware in one place.
 */
static void pci_report(void)
{
	int missing = 0;

	for (int i = 0; i < pci_count; i++) {
		const struct pci_dev *d = &pci_devs[i];

		kprintf("PCI:    %02x:%02x.%u %04x:%04x %s, ", d->bus, d->dev, d->func, d->vendor,
			d->device, pci_class_name(d));
		switch (pci_used[i].use) {
		case PCI_DRIVER:
			kprintf("driver %s\n", pci_used[i].driver);
			break;
		case PCI_FAILED:
			kprintf("driver %s could not use it\n", pci_used[i].driver);
			missing++;
			break;
		case PCI_BUILT_IN:
			kprintf("needs no driver\n");
			break;
		default:
			kprintf("no driver\n");
			missing++;
			break;
		}
	}
	if (pci_count)
		kprintf("PCI:    %d of %d device%s without a working driver\n", missing, pci_count,
			pci_count == 1 ? "" : "s");
}

/* Disks on every AHCI controller, then the NVMe SSDs, registered as read-only block
 * devices; then the FAT32 volumes: on a whole disk, or in the partitions of a disk with a
 * GPT. */
#define MAX_DISKS   4
#define NVME_MAX    2
#define MAX_VOLUMES (MAX_DISKS * 2)

static struct ahci_disk disks[MAX_DISKS];
static struct nvme_disk nvmes[NVME_MAX];
static struct block_dev *disk_dev[MAX_DISKS]; /* every disk: AHCI, NVMe, virtio, USB sticks */
static struct gpt_part parts[MAX_DISKS][GPT_MAX_PARTS];
static struct fat32 volumes[MAX_VOLUMES];
static int volume_disk[MAX_VOLUMES];   /* the disk (in disk_dev) each volume is on */
static bool volume_whole[MAX_VOLUMES]; /* on the whole disk, not in a partition */
static const struct gpt_part *volume_part[MAX_VOLUMES]; /* its partition, if in one */
static int boot_volume = -1; /* the volume the loader was read from, if known */
static int ahci_count, disk_count, volume_count;

/* Mount the FAT32 volume on dev, if it holds one, as the next volume. */
static void mount_volume(const struct block_dev *dev, int disk, const struct gpt_part *part)
{
	bool whole = part == NULL;

	if (volume_count == MAX_VOLUMES)
		return;
	if (fat32_mount(&volumes[volume_count], dev) != 0) {
		kprintf("FS:     no FAT32 volume on %s\n", dev->name);
		return;
	}
	kprintf("FS:     FAT32 volume \"%s\" on %s\n", volumes[volume_count].label, dev->name);
	volume_disk[volume_count] = disk;
	volume_whole[volume_count] = whole;
	volume_part[volume_count] = part;
	volume_count++;
}

/* A disk with no FAT32 volume of its own may have a GPT: mount its partitions. */
static void mount_partitions(int d)
{
	bool backup;
	int n = gpt_scan(disk_dev[d], parts[d], GPT_MAX_PARTS, &backup);

	if (n < 0) {
		kprintf("FS:     no FAT32 volume on %s\n", disk_dev[d]->name);
		return;
	}
	kprintf("Part:   %s: GPT with %d partition%s%s\n", disk_dev[d]->name, n, n == 1 ? "" : "s",
		backup ? " (primary table damaged, backup used)" : "");
	for (int k = 0; k < n; k++) {
		block_register(&parts[d][k].blk);
		mount_volume(&parts[d][k].blk, d, &parts[d][k]);
	}
}

/* The FAT32 volume on disk i: on the whole disk, or in its GPT partitions. */
static void mount_disk(int i)
{
	struct fat32 probe;

	if (fat32_mount(&probe, disk_dev[i]) == 0)
		mount_volume(disk_dev[i], i, NULL);
	else
		mount_partitions(i);
}

/* NVMe SSDs, reported only when there are any (most VMs have none, and the boot report
 * must fit on one screen). */
static void nvme_init(void)
{
	int n = 0;

	for (int i = 0; i < pci_count && n < NVME_MAX && disk_count < MAX_DISKS; i++) {
		const struct pci_dev *p = &pci_devs[i];
		const char *why;

		if (p->class_code != PCI_CLASS_STORAGE || p->subclass != PCI_SUBCLASS_NVME ||
		    p->prog_if != PCI_PROGIF_NVME)
			continue;
		if (nvme_probe(p, x86_mmu_map_device, &nvmes[n], &why) != 0) {
			pci_claim(p, "nvme", false);
			kprintf("Disk:   NVMe controller %02x:%02x.%u cannot be used (%s)\n",
				p->bus, p->dev, p->func, why);
			continue;
		}
		nvmes[n].name[4] = (char)('0' + n);
		kprintf("Disk:   %s: \"%s\", %lu MiB in namespace %u, %u-byte sectors, read-only\n",
			nvmes[n].name, nvmes[n].model,
			(unsigned long)(nvmes[n].sectors / (1024 * 1024 / nvmes[n].sector_size)),
			nvmes[n].nsid, nvmes[n].sector_size);
		pci_claim(p, "nvme", true);
		block_register(&nvmes[n].blk);
		disk_dev[disk_count++] = &nvmes[n].blk;
		n++;
	}
}

/* virtio block devices over PCI (QEMU/KVM, Proxmox), read-only like the other PC disks,
 * reported only when there are any. */
#define VBLK_MAX 2

struct vblk {
	struct virtio_blk dev;
	struct block_dev blk;
	char name[6];
	u8 *bounce; /* page the device reads into; copied out, so callers' buffers never
		     * reach the device (as with the other PC disks) */
};

static struct vblk vblks[VBLK_MAX];

static int vblk_read(void *ctx, u64 sector, void *buf, u32 count)
{
	struct vblk *v = ctx;
	u8 *out = buf;
	const u32 per = PMM_PAGE_SIZE / VIRTIO_BLK_SECTOR_SIZE;

	if (sector > v->dev.sectors || count > v->dev.sectors - sector)
		return -1;
	while (count) {
		u32 n = count < per ? count : per;

		if (virtio_blk_rw(&v->dev, sector, v->bounce, n, false) != 0)
			return -1;
		memcpy(out, v->bounce, n * VIRTIO_BLK_SECTOR_SIZE);
		out += n * VIRTIO_BLK_SECTOR_SIZE;
		sector += n;
		count -= n;
	}
	return 0;
}

static int vblk_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1; /* read-only */
}

static void virtio_disks_init(void)
{
	int n = 0;

	for (int i = 0; i < pci_count && n < VBLK_MAX && disk_count < MAX_DISKS; i++) {
		const struct pci_dev *p = &pci_devs[i];
		struct vblk *v = &vblks[n];
		const char *why;

		if (!virtio_pci_is_blk(p))
			continue;
		if (!v->bounce)
			v->bounce = (u8 *)pmm_alloc_page();
		if (!v->bounce)
			return;
		if (virtio_pci_blk_probe(p, x86_mmu_map_device, &v->dev, &why) != 0) {
			pci_claim(p, "virtio-blk", false);
			kprintf("Disk:   virtio disk %02x:%02x.%u cannot be used (%s)\n", p->bus,
				p->dev, p->func, why);
			continue;
		}
		v->name[0] = 'v';
		v->name[1] = 'b';
		v->name[2] = 'l';
		v->name[3] = 'k';
		v->name[4] = (char)('0' + n);
		v->blk = (struct block_dev){.name = v->name,
					    .sectors = v->dev.sectors,
					    .sector_size = VIRTIO_BLK_SECTOR_SIZE,
					    .read_only = true,
					    .ctx = v,
					    .read = vblk_read,
					    .write = vblk_write};
		kprintf("Disk:   %s: virtio at %02x:%02x.%u, %lu MiB, read-only\n", v->name, p->bus,
			p->dev, p->func, (unsigned long)(v->dev.sectors / (1024 * 1024 / 512)));
		pci_claim(p, "virtio-blk", true);
		block_register(&v->blk);
		disk_dev[disk_count++] = &v->blk;
		n++;
	}
}

static void disks_init(void)
{
	int n = 0;

	for (int i = 0; i < pci_count && n < MAX_DISKS; i++) {
		const struct pci_dev *p = &pci_devs[i];

		if (p->class_code != PCI_CLASS_STORAGE || p->subclass != PCI_SUBCLASS_SATA ||
		    p->prog_if != PCI_PROGIF_AHCI)
			continue;
		int found = ahci_probe(p, x86_mmu_map_device, &disks[n], MAX_DISKS - n);

		pci_claim(p, "ahci", found >= 0);
		if (found < 0)
			kprintf("Disk:   AHCI controller %02x:%02x.%u cannot be used\n", p->bus,
				p->dev, p->func);
		for (int k = 0; k < found; k++, n++) {
			/* Names follow the order across controllers: ahci0, ahci1, ... */
			disks[n].name[4] = (char)('0' + n);
			block_register(&disks[n].blk);
			disk_dev[n] = &disks[n].blk;
			kprintf("Disk:   %s: \"%s\", %lu MiB, read-only\n", disks[n].name,
				disks[n].model,
				(unsigned long)(disks[n].blk.sectors / (1024 * 1024 / 512)));
		}
	}
	if (n == 0)
		kprintf("Disk:   no AHCI disks\n");
	ahci_count = disk_count = n;
	nvme_init();
	virtio_disks_init();
	for (int i = 0; i < disk_count; i++)
		mount_disk(i);
}

/* USB host controllers (xHCI), reported only when there are any: started, and the
 * devices on their ports addressed and identified; boot keyboards and mice are polled on every
 * timer tick. */
#define XHCI_MAX 2

static struct xhci xhcis[XHCI_MAX];
static int xhci_count;

/* USB sticks, as read-only block devices usb0, usb1, ... */
#define STICK_MAX 2

struct usb_stick {
	struct block_dev blk;
	char name[5];
	struct xhci *x;
	struct xhci_device *d;
};

static struct usb_stick sticks[STICK_MAX];

static int stick_read(void *ctx, u64 sector, void *buf, u32 count)
{
	struct usb_stick *s = ctx;

	return xhci_msc_read(s->x, s->d, sector, buf, count);
}

static int stick_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1; /* read-only */
}

/* Register stick d as the next disk and mount its volume. */
static void stick_add(struct xhci *x, struct xhci_device *d)
{
	static int count;

	if (count == STICK_MAX || disk_count == MAX_DISKS)
		return;
	struct usb_stick *s = &sticks[count];

	s->name[0] = 'u';
	s->name[1] = 's';
	s->name[2] = 'b';
	s->name[3] = (char)('0' + count++);
	s->x = x;
	s->d = d;
	s->blk = (struct block_dev){.name = s->name,
				    .sectors = d->msc_blocks,
				    .sector_size = d->msc_block_size,
				    .read_only = true,
				    .ctx = s,
				    .read = stick_read,
				    .write = stick_write};
	block_register(&s->blk);
	disk_dev[disk_count] = &s->blk;
	mount_disk(disk_count++);
}

/* virtio keyboards over PCI (QEMU/KVM, Proxmox), polled like the USB ones. */
#define VKBD_MAX 2

static struct virtio_input vkbds[VKBD_MAX];
static int vkbd_count;

/* On every timer tick: USB controllers and virtio keyboards. */
static void device_poll(void)
{
	for (int n = 0; n < xhci_count; n++)
		xhci_poll(&xhcis[n]);
	for (int n = 0; n < vkbd_count; n++)
		virtio_input_poll(&vkbds[n]);
}

static void virtio_keyboards_init(void)
{
	int n = 0;

	for (int i = 0; i < pci_count && n < VKBD_MAX; i++) {
		const struct pci_dev *p = &pci_devs[i];
		const char *why;

		if (!virtio_pci_is_input(p))
			continue;
		if (virtio_pci_input_probe(p, x86_mmu_map_device, &vkbds[n], &why) != 0) {
			pci_claim(p, "virtio-input", false);
			kprintf("Keys:   virtio input %02x:%02x.%u not used (%s)\n", p->bus, p->dev,
				p->func, why);
			continue;
		}
		pci_claim(p, "virtio-input", true);
		kprintf("Keys:   virtio keyboard \"%s\" at %02x:%02x.%u, polled\n", vkbds[n].name,
			p->bus, p->dev, p->func);
		n++;
	}
	vkbd_count = n;
	if (n)
		time_set_poll(device_poll);
}

static const char *speed_name(enum xhci_speed s)
{
	switch (s) {
	case XHCI_SPEED_LOW:
		return "low";
	case XHCI_SPEED_FULL:
		return "full";
	case XHCI_SPEED_HIGH:
		return "high";
	default:
		return "super";
	}
}

static void usb_init(void)
{
	int n = 0;

	for (int i = 0; i < pci_count && n < XHCI_MAX; i++) {
		const struct pci_dev *p = &pci_devs[i];
		const char *why;

		if (p->class_code != PCI_CLASS_SERIAL_BUS || p->subclass != PCI_SUBCLASS_USB ||
		    p->prog_if != PCI_PROGIF_XHCI)
			continue;
		if (xhci_probe(p, x86_mmu_map_device, &xhcis[n], &why) != 0) {
			pci_claim(p, "xhci", false);
			kprintf("USB:    xHCI controller %02x:%02x.%u cannot be used (%s)\n",
				p->bus, p->dev, p->func, why);
			continue;
		}
		pci_claim(p, "xhci", true);
		struct xhci *x = &xhcis[n++];
		u32 found = xhci_enumerate(x), connected = 0;

		for (u32 port = 1; port <= x->max_ports; port++)
			connected += xhci_port_speed(x, port) != XHCI_SPEED_NONE;
		kprintf("USB:    xHCI %x.%x at %02x:%02x.%u, %u ports, %u slots; %u of %u devices "
			"set up\n",
			x->version >> 8, (x->version >> 4) & 0xfu, p->bus, p->dev, p->func,
			x->max_ports, x->max_slots, found, connected);
		for (u32 k = 0; k < found; k++) {
			const struct xhci_device *d = &x->devices[k];

			kprintf("USB:    port %u, %s speed: %04x:%04x, USB %x.%02x, class "
				"%02x/%02x/%02x%s\n",
				d->port, speed_name(d->speed), d->vendor, d->product,
				d->usb_version >> 8, d->usb_version & 0xffu, d->device_class,
				d->subclass, d->protocol,
				d->keyboard  ? ", keyboard"
				: d->mouse   ? ", mouse"
				: d->tablet  ? ", tablet"
				: d->storage ? ", storage"
					     : "");
			if (d->storage)
				kprintf("USB:    port %u: \"%s %s\", %lu MiB in %u-byte blocks%s, "
					"read-only\n",
					d->port, d->msc_id.vendor, d->msc_id.product,
					(unsigned long)(d->msc_blocks * d->msc_block_size >> 20),
					d->msc_block_size,
					d->msc_id.removable ? ", removable" : "");
		}
	}
	xhci_count = n;
	if (n)
		time_set_poll(device_poll);
	/* sticks last: reading them uses the event ring the timer tick now polls */
	for (int c = 0; c < n; c++)
		for (u32 k = 0; k < xhcis[c].device_count; k++)
			if (xhcis[c].devices[k].storage)
				stick_add(&xhcis[c], &xhcis[c].devices[k]);
}

/*
 * The volume the loader was read from, by its partition's unique GUID (the loader reads
 * it from the firmware's device path): programs and the shell use it. On a PC with
 * Windows, the SSD's own EFI system partition is mounted before a boot stick. Without a
 * known partition (a boot disk without a GPT), the first volume is used.
 */
static void boot_volume_init(const struct boot_info *bi)
{
	if (!bi->boot_part_known)
		return;
	for (int v = 0; v < volume_count && boot_volume < 0; v++) {
		const struct gpt_part *p = volume_part[v];
		bool same = p != NULL;

		for (u32 b = 0; same && b < GPT_GUID_LEN; b++)
			same = p->guid[b] == bi->boot_part_guid[b];
		if (same)
			boot_volume = v;
	}
	if (boot_volume >= 0)
		kprintf("Boot:   volume \"%s\" on %s, the partition the loader was read from\n",
			volumes[boot_volume].label, volumes[boot_volume].dev->name);
	else
		kprintf("Boot:   the partition the loader was read from is not mounted\n");
}

/* The boot volume, else the first FAT32 volume, or -1: programs are loaded from it, and
 * their files (kernel/file.c) live on it. */
static int program_volume(void)
{
	return boot_volume >= 0 ? boot_volume : volume_count > 0 ? 0 : -1;
}

/* Normal kernels and the disk self-test load programs from the disk. */
#if !defined(KERNEL_SELFTEST) || defined(KERNEL_TEST_DISK)

/* Yields to wait for a program to end before giving up on it. */
#define PROGRAM_WAIT_SPINS 1000u

/* Start name from the program volume and wait for it to end: its exit code, or -2 if it
 * did not start or end. */
static int run_program(const char *name, u64 arg, u32 perms)
{
	int v = program_volume();
	struct user_proc *p = v < 0 ? NULL : exec_file(&volumes[v], name, arg, perms);

	if (!p)
		return -2;
	for (u32 spins = 0; !p->exited && spins < PROGRAM_WAIT_SPINS; spins++)
		thread_yield();
	if (!p->exited)
		return -2; /* still running: left alone, never freed under it */

	int code = p->exit_code;

	user_release(p);
	return code;
}
#endif

#if !defined(KERNEL_SELFTEST)
/* The program started from the disk once the kernel is up, allowed to print only, before
 * the shell. Self-test kernels leave both out: they measure threads and memory themselves. */
#define FIRST_PROGRAM "HELLO.BIN"

static void run_first_program(bool user_ok)
{
	int v = program_volume();

	if (!user_ok || v < 0) {
		kprintf("Exec:   no %s started (%s)\n", FIRST_PROGRAM,
			user_ok ? "no FAT32 volume" : "programs refused");
		return;
	}
	kprintf("Exec:   starting %s from %s\n", FIRST_PROGRAM, volumes[v].dev->name);
	int code = run_program(FIRST_PROGRAM, 0, PERM_CONSOLE);

	if (code == -2)
		kprintf("Exec:   %s did not run\n", FIRST_PROGRAM);
}
#endif

#if defined(KERNEL_TEST_DISK)
/* Adler-32 (RFC 1950, 8.2), as the ARM boards' FAT32 self-test reports files. */
static u32 adler32(const u8 *p, usize n)
{
	u32 a = 1, b = 0;

	for (usize i = 0; i < n; i++) {
		a = (a + p[i]) % 65521u;
		b = (b + a) % 65521u;
	}
	return b << 16 | a;
}

/* user/x86_64/hello.S exits with its argument plus one. */
#define SELFTEST_EXEC_ARG 41u

/*
 * Load HELLO.BIN from the test disk and run it twice: with the console permission, and
 * without it (it must be refused printing, as the boot test checks, but still run). A
 * missing file must not start, and no memory may be lost.
 */
static void selftest_exec(void)
{
	const char *why;
	usize pages_before = pmm_free_count() + heap_page_count();
	bool ok = arch_user_allowed(&why);
	int with_console = ok ? run_program("HELLO.BIN", SELFTEST_EXEC_ARG, PERM_CONSOLE) : -2;
	int without = ok ? run_program("hello.bin", SELFTEST_EXEC_ARG, PERM_NONE) : -2;

	ok = ok && with_console == (int)SELFTEST_EXEC_ARG + 1 &&
	     without == (int)SELFTEST_EXEC_ARG + 1 &&
	     run_program("MISSING.BIN", 0, PERM_CONSOLE) == -2 &&
	     pmm_free_count() + heap_page_count() == pages_before;
	if (ok)
		kprintf("Self-test: exec OK (HELLO.BIN loaded from %s ran twice, exit code %d)\n",
			volumes[program_volume()].dev->name, with_console);
	else
		kprintf("Self-test: exec FAILED (exit codes %d and %d)\n", with_console, without);
}

/*
 * Reads from d: sector 0's boot signature; 20 sectors from 0 (crossing a driver's 8-sector
 * bounce page twice; the first sectors hold the boot sector and file system or partition
 * headers, so misplaced data shows) must equal the same sectors read one by one; the last
 * sector. Then
 * requests outside the disk or overflowing it (also sector 2^32, which a driver cutting
 * sector numbers to 32 bits would read as sector 0, when the disk is smaller than that),
 * and every write, must be refused by the block layer and by the driver itself. Between
 * them, CHECK_READS_STRESS single reads, so every ring and queue wraps around.
 */
#define CHECK_READS_STRESS 400u

static void check_reads(struct block_dev *d, bool *ok_out, bool *refused_out)
{
	static u8 one[512], many[20 * 512];
	bool ok = block_read(d, 0, one, 1) == 0 && one[510] == 0x55 && one[511] == 0xaa;

	ok = ok && block_read(d, 0, many, 20) == 0;
	for (u32 s = 0; ok && s < 20; s++) {
		ok = block_read(d, s, one, 1) == 0;
		for (u32 b = 0; ok && b < 512; b++)
			ok = one[b] == many[s * 512 + b];
	}
	/* Many single reads in a row: every ring and queue of the driver wraps around at
	 * least once (a USB stick uses three transfer TRBs per read, of 255 per ring). */
	for (u32 i = 0; ok && i < CHECK_READS_STRESS; i++) {
		u32 s = i % 20;

		ok = block_read(d, s, one, 1) == 0;
		for (u32 b = 0; ok && b < 512; b++)
			ok = one[b] == many[s * 512 + b];
	}
	*ok_out = ok && block_read(d, d->sectors - 1, one, 1) == 0;
	*refused_out =
	    block_read(d, d->sectors, one, 1) < 0 && block_read(d, d->sectors - 1, many, 2) < 0 &&
	    block_read(d, ~(u64)0, one, 2) < 0 && block_write(d, 0, one, 1) < 0 &&
	    d->read(d->ctx, d->sectors, one, 1) < 0 &&
	    d->read(d->ctx, d->sectors - 1, many, 2) < 0 && d->read(d->ctx, ~(u64)0, one, 2) < 0 &&
	    (d->sectors > (u64)1 << 32 || d->read(d->ctx, (u64)1 << 32, one, 1) < 0) &&
	    d->write(d->ctx, 0, one, 1) < 0;
}

/*
 * The AHCI driver against the test disk (check_reads), then every NVMe SSD the same way;
 * files must come back whole through FAT32 from the test disk.
 */
static void selftest_disk(void)
{
	static u8 file[4096];
	int t = -1;

	/* The test disk: the last FAT32 volume on a whole AHCI disk. */
	for (int i = 0; i < volume_count; i++)
		if (volume_whole[i] && volume_disk[i] < ahci_count)
			t = i;
	if (t < 0 || volume_disk[t] >= ahci_count) {
		kprintf("Self-test: AHCI disk FAILED (no FAT32 test disk)\n");
		return;
	}
	struct ahci_disk *disk = &disks[volume_disk[t]];
	bool ok, refused;

	check_reads(&disk->blk, &ok, &refused);
	kprintf("Self-test: AHCI reads %s, bad requests and writes %s\n", ok ? "OK" : "FAILED",
		refused ? "refused" : "NOT refused");
	/* Every NVMe SSD (the pc-nvme run puts the boot image on one) the same way. */
	for (int i = 0; i < NVME_MAX; i++) {
		if (!nvmes[i].blk.read)
			continue;
		bool n_ok, n_refused;

		check_reads(&nvmes[i].blk, &n_ok, &n_refused);
		kprintf("Self-test: NVMe %s reads %s, bad requests and writes %s\n", nvmes[i].name,
			n_ok && !nvmes[i].failed ? "OK" : "FAILED",
			n_refused ? "refused" : "NOT refused");
	}

	/* Every virtio disk (the pc-virtio run puts copies of the test disk on them). */
	for (int i = 0; i < VBLK_MAX; i++) {
		if (!vblks[i].blk.read)
			continue;
		bool v_ok, v_refused;

		check_reads(&vblks[i].blk, &v_ok, &v_refused);
		kprintf("Self-test: virtio %s reads %s, bad requests and writes %s\n",
			vblks[i].name, v_ok && !vblks[i].dev.failed ? "OK" : "FAILED",
			v_refused ? "refused" : "NOT refused");
	}

	/* Every USB stick (the pc-usbstick run puts a copy of the test disk on one) too. */
	for (int i = 0; i < STICK_MAX; i++) {
		if (!sticks[i].blk.read || sticks[i].blk.sector_size != 512)
			continue;
		bool s_ok, s_refused;

		check_reads(&sticks[i].blk, &s_ok, &s_refused);
		kprintf("Self-test: USB %s reads %s, bad requests and writes %s\n", sticks[i].name,
			s_ok && !sticks[i].d->msc_failed ? "OK" : "FAILED",
			s_refused ? "refused" : "NOT refused");
	}

	static const char *const names[] = {"HELLO.TXT", "NOTES.TXT"};

	for (u32 i = 0; i < ARRAY_SIZE(names); i++) {
		struct fat32_file f;

		if (fat32_find(&volumes[t], names[i], &f) != 0 || f.size > sizeof(file) ||
		    fat32_read(&volumes[t], &f, 0, file, f.size) != (long)f.size) {
			kprintf("Self-test: AHCI disk FAILED (cannot read %s)\n", names[i]);
			return;
		}
		kprintf("Self-test: read %s %u bytes adler32 %x from %s\n", names[i], f.size,
			adler32(file, f.size), disk->name);
	}
	if (ok && refused && !disk->failed)
		kprintf("Self-test: AHCI disk OK\n");
	selftest_exec();
}
#endif

void x86_start(const struct boot_info *bi) ATTR_NORETURN;

void x86_start(const struct boot_info *bi)
{
	/* Before anything else, so every function that checks the stack canary sees one
	 * value from start to end. */
	const char *canary = hardening_init();

	/* The console (kernel/console.c) writes to COM1 through the HAL and keeps what it
	 * printed for the screen, which is attached once memory is up. */
	uart16550_init(COM1);
	console_init();
	kprintf("\n%s %s\n", OS001_NAME, OS001_VERSION);
	kprintf("Board:  pc (x86_64, UEFI)\n");
	x86_cpu_init();
	kprintf("CPU:    own GDT, TSS and IDT loaded; CPU exceptions are reported\n");
	hypervisor_report();
	x86_syscall_init();

	if (!bi || bi->magic != BOOT_INFO_MAGIC || bi->nregions > BOOT_INFO_MAX_REGIONS) {
		kprintf("Boot:   no valid boot information from the loader, halting\n");
		for (;;)
			__asm__ volatile("cli; hlt");
	}
	kprintf("Kernel: %p - %p\n", (void *)bi->kernel_base, (void *)bi->kernel_end);

	u64 usable = 0, total = 0;
	u32 nusable = 0;

	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		total += r->size;
		if (r->type == BOOT_MEM_USABLE) {
			usable += r->size;
			nusable++;
		}
	}
	kprintf("RAM:    %lu MiB usable in %u regions (memory map: %u regions, %lu MiB)\n",
		(unsigned long)(usable >> 20), nusable, bi->nregions, (unsigned long)(total >> 20));
	/* The rest, one line per type (a real PC has dozens of small regions). */
	for (u32 type = BOOT_MEM_LOADER; type <= BOOT_MEM_RESERVED; type++) {
		u64 bytes = 0;
		u32 n = 0;

		for (u32 i = 0; i < bi->nregions; i++)
			if (bi->regions[i].type == type) {
				bytes += bi->regions[i].size;
				n++;
			}
		if (n)
			kprintf("        %s: %lu KiB in %u region%s\n", region_names[type],
				(unsigned long)(bytes >> 10), n, n == 1 ? "" : "s");
	}
	if (bi->fb.format != BOOT_FB_NONE)
		kprintf("Screen: %ux%u, 32-bit %s pixels at %p (from UEFI)\n", bi->fb.width,
			bi->fb.height, bi->fb.format == BOOT_FB_XRGB8888 ? "XRGB" : "XBGR",
			(void *)bi->fb.base);
	else
		kprintf("Screen: none from UEFI\n");
	x86_mem_init(bi);
	x86_mmu_init(bi);
	random_init(NULL, canary);
	heap_init();
	thread_init();
	screen_init(bi);
	interrupts_init(bi);
	disks_init();
	usb_init();
	virtio_keyboards_init();
	pci_report();
	boot_volume_init(bi);
	file_set_volume(program_volume() >= 0 ? &volumes[program_volume()] : NULL);
	const char *why;
	bool user_ok = arch_user_allowed(&why);

	kprintf("User:   programs %s: %s\n", user_ok ? "allowed" : "refused", why);
	keyboard_init();
	kprintf("Hello from OS-001 on x86_64!\n");
#if !defined(KERNEL_SELFTEST)
	run_first_program(user_ok);
	/* The shell on the PC keyboard, the screen and COM1; it never returns. */
	int v = program_volume();

	shell_run(v >= 0 ? &volumes[v] : NULL);
#endif
#if defined(KERNEL_TEST_PMM)
	selftest_pmm();
#elif defined(KERNEL_TEST_FAULT)
	/* Must end in the exception report, never return here. */
	kprintf("Self-test: triggering an invalid opcode exception\n");
	__asm__ volatile("ud2");
#elif defined(KERNEL_TEST_STACK)
	/*
	 * With a non-canonical stack pointer, the CPU cannot push the #UD frame (a #SS), nor
	 * the #SS frame: a double fault, which must be reported from its own IST stack.
	 */
	kprintf("Self-test: invalid opcode with a broken stack pointer\n");
	__asm__ volatile("movabsq $0x8000000000000000, %%rsp\n\tud2" : : : "memory");
#elif defined(KERNEL_TEST_RODATA)
	/* Must end in a page fault (protection violation, write) whose CR2 is this address. */
	uptr ro = (uptr)&selftest_const;

	HIDE_VALUE(ro);
	kprintf("Self-test: write to read-only data at %p\n", (void *)ro);
	*(volatile u32 *)ro = 2;
	kprintf("Self-test: rodata FAILED (the write did not fault)\n");
#elif defined(KERNEL_TEST_NX)
	/* Must end in a page fault (instruction fetch) whose CR2 is this address. */
	uptr code = (uptr)selftest_code;

	HIDE_VALUE(code);
	kprintf("Self-test: jump to data at %p\n", (void *)code);
	((void (*)(void))code)();
	kprintf("Self-test: nx FAILED (data ran as code)\n");
#elif defined(KERNEL_TEST_NULL)
	/* Page 0 is unmapped: must end in a page fault (not present) whose CR2 is 0. */
	uptr null = 0;

	HIDE_VALUE(null);
	kprintf("Self-test: load from NULL at %p\n", (void *)null);
	(void)*(volatile u32 *)null;
	kprintf("Self-test: null FAILED (the load did not fault)\n");
#elif defined(KERNEL_TEST_GUARD)
	/*
	 * A push just below the boot stack hits the unmapped guard page: a page fault, whose
	 * own frame cannot be pushed either, so a double fault reported from its IST stack.
	 */
	kprintf("Self-test: push below the boot stack, guard page at %p\n",
		(void *)((uptr)boot_stack_bottom - 4096));
	__asm__ volatile("movq %0, %%rsp\n\tpushq $0" : : "r"(boot_stack_bottom) : "memory");
	kprintf("Self-test: guard FAILED (the push did not fault)\n");
#elif defined(KERNEL_TEST_IRQ)
	/* The IDT's interrupt entry, dispatch, end of interrupt and the return. */
	irq_register(SELFTEST_VEC, selftest_irq_handler, NULL);
	hal_irq_raise(SELFTEST_VEC);
	for (int i = 0; i < SELFTEST_IRQ_TRIES && !irq_seen; i++)
		arch_wait_for_interrupt();
	if (irq_seen == SELFTEST_VEC + 1)
		kprintf("Self-test: IRQ %u received and returned\n", SELFTEST_VEC);
	else
		kprintf("Self-test: IRQ FAILED (seen=%u)\n", irq_seen);

	/* An interrupt with no handler is reported and disabled, so raising it again is silent. */
	hal_irq_enable(SELFTEST_VEC_NOHANDLER);
	for (int round = 0; round < 2; round++) {
		hal_irq_raise(SELFTEST_VEC_NOHANDLER);
		u64 t0 = time_ticks();

		while (time_ticks() - t0 < SELFTEST_QUIET_TICKS)
			arch_wait_for_interrupt();
	}
	if (irq_unhandled_count() == 1)
		kprintf("Self-test: unhandled IRQ %u reported once and disabled\n",
			SELFTEST_VEC_NOHANDLER);
	else
		kprintf("Self-test: unhandled IRQ FAILED (count=%lu)\n",
			(unsigned long)irq_unhandled_count());
#elif defined(KERNEL_TEST_IOAPIC)
	/* A device interrupt end to end: the 8254 -> ISA IRQ 0 -> I/O APIC (after the MADT's
	 * override) -> vector -> dispatch; then masked again, it must stop. */
	u32 vec = pc_isa_irq(0);

	irq_register(vec, selftest_isa0, NULL);
	outb(SELFTEST_PIT_CMD, SELFTEST_PIT_RATE);
	outb(SELFTEST_PIT_CH0, (u8)SELFTEST_PIT_COUNT);
	outb(SELFTEST_PIT_CH0, (u8)(SELFTEST_PIT_COUNT >> 8));
	u64 t0 = time_ticks();

	while (isa0_seen < SELFTEST_IOAPIC_IRQS && time_ticks() - t0 < SELFTEST_IOAPIC_TICKS)
		arch_wait_for_interrupt();
	hal_irq_disable(vec);
	u32 seen = isa0_seen;
	u64 dropped0 = pc_irq_dropped();

	/* Masked at the I/O APIC, nothing may arrive at all (one already in flight at most). */
	t0 = time_ticks();
	while (time_ticks() - t0 < 5)
		arch_wait_for_interrupt();
	if (vec && seen >= SELFTEST_IOAPIC_IRQS && isa0_seen == seen &&
	    pc_irq_dropped() - dropped0 <= 1)
		kprintf("Self-test: I/O APIC delivered ISA IRQ 0 on vector %u and masked it\n",
			vec);
	else
		kprintf("Self-test: I/O APIC FAILED (vector %u, %u then %u interrupts)\n", vec,
			seen, isa0_seen);
#elif defined(KERNEL_TEST_KEYBOARD)
	selftest_keyboard();
#elif defined(KERNEL_TEST_POINTER)
	selftest_pointer();
#elif defined(KERNEL_TEST_DISK)
	selftest_disk();
#elif defined(KERNEL_TEST_USER)
	selftest_user();
#elif defined(KERNEL_TEST_SMASH)
	selftest_smash();
#elif defined(KERNEL_TEST_HEAPSMASH)
	selftest_heapsmash();
#elif defined(KERNEL_TEST_KSTACK)
	selftest_kstack();
#elif defined(KERNEL_TEST_TIMER)
	/* Ticks must arrive, and at the right rate measured against the time-stamp counter. */
	u64 start_ticks = time_ticks();
	u64 start_ms = time_uptime_ms();

	while (time_ticks() - start_ticks < SELFTEST_TICKS)
		arch_wait_for_interrupt();

	u64 elapsed_ms = time_uptime_ms() - start_ms;
	u64 expect_ms = SELFTEST_TICKS * 1000u / TIME_TICK_HZ;
	u64 slack_ms = expect_ms * SELFTEST_TOLERANCE_PCT / 100u;

	if (elapsed_ms + slack_ms >= expect_ms && elapsed_ms <= expect_ms + slack_ms)
		kprintf("Self-test: timer OK (%u ticks in %lu ms)\n", SELFTEST_TICKS,
			(unsigned long)elapsed_ms);
	else
		kprintf("Self-test: timer FAILED (%u ticks in %lu ms, expected %lu ms)\n",
			SELFTEST_TICKS, (unsigned long)elapsed_ms, (unsigned long)expect_ms);
#endif
	/* Idle with interrupts on: the tick keeps running. */
	for (;;)
		arch_wait_for_interrupt();
}
