/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * AHCI driver for SATA disks, read-only, written from the Serial ATA AHCI 1.3.1
 * specification (section numbers below) and ATA/ATAPI Command Set ACS-3 for the
 * commands. One command at a time per port, polled: no interrupts.
 *
 * The controller reads and writes memory on its own (DMA), and there is no IOMMU yet to
 * stop it, so the driver keeps what it hands the device small: each port gets one page
 * for its command structures and one page to read data into (a bounce buffer), and the
 * data is copied from there to the caller. The device never learns any other address.
 * Its answers are checked (signature, identify data, the byte count it reports), every
 * wait has a time limit, and a port whose command fails is not used again.
 */

#include "drivers/ahci.h"
#include "hal.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"

/* PCI configuration registers (PCI Local Bus Specification 3.0, 6.2). */
#define PCI_COMMAND		 0x04
#define PCI_COMMAND_MEMORY	 (1u << 1)
#define PCI_COMMAND_BUS_MASTER	 (1u << 2)
#define PCI_COMMAND_INTX_DISABLE (1u << 10)
#define PCI_BAR5		 0x24 /* ABAR: the HBA's registers (2.1.11) */
#define ABAR_ALIGN		 0x2000u
#define ABAR_SIZE		 0x1100u /* generic registers, then 32 ports of 0x80 */

/* Generic host control (3.1). */
#define HBA_CAP	      0x00
#define HBA_GHC	      0x04
#define HBA_PI	      0x0c
#define HBA_CAP2      0x24
#define HBA_BOHC      0x28
#define CAP_S64A      (1u << 31) /* 64-bit addressing */
#define GHC_AE	      (1u << 31) /* AHCI enable */
#define GHC_IE	      (1u << 1)	 /* interrupt enable */
#define CAP2_BOH      (1u << 0)	 /* BIOS/OS handoff supported */
#define BOHC_BOS      (1u << 0)	 /* BIOS owns the controller */
#define BOHC_OOS      (1u << 1)	 /* OS owns the controller */
#define HBA_PORTS     32
#define HBA_PORT_BASE 0x100u
#define HBA_PORT_SIZE 0x80u

/* Port registers (3.3). */
#define PX_CLB		 0x00
#define PX_CLBU		 0x04
#define PX_FB		 0x08
#define PX_FBU		 0x0c
#define PX_IS		 0x10
#define PX_IE		 0x14
#define PX_CMD		 0x18
#define PX_TFD		 0x20
#define PX_SIG		 0x24
#define PX_SSTS		 0x28
#define PX_SERR		 0x30
#define PX_CI		 0x38
#define CMD_ST		 (1u << 0)  /* start processing the command list */
#define CMD_SUD		 (1u << 1)  /* spin up device */
#define CMD_POD		 (1u << 2)  /* power on device */
#define CMD_FRE		 (1u << 4)  /* FIS receive enable */
#define CMD_FR		 (1u << 14) /* FIS receive running */
#define CMD_CR		 (1u << 15) /* command list running */
#define IS_TFES		 (1u << 30) /* task file error */
#define TFD_ERR		 (1u << 0)
#define TFD_DRQ		 (1u << 3)
#define TFD_BSY		 (1u << 7)
#define SSTS_DET_MASK	 0xfu
#define SSTS_DET_PRESENT 0x3u	     /* device present, link up */
#define SIG_ATA		 0x00000101u /* a disk, not ATAPI or a port multiplier */
#define ALL_BITS	 0xffffffffu

/* Layout of the port's page: command list (1 KiB aligned, 4.2.2), received FISes
 * (256-byte aligned, 4.2.1), then the command table for slot 0 (128-byte aligned,
 * 4.2.3) with its single physical region descriptor at 0x80. */
#define MEM_CLB	      0x000u
#define MEM_FB	      0x400u
#define MEM_CT	      0x800u
#define CT_CFIS	      0x00u
#define CT_PRDT	      0x80u
#define CH_CFL_DWORDS 5u	 /* a register host-to-device FIS is 5 dwords */
#define CH_PRDTL_ONE  (1u << 16) /* one PRD entry */

/* Register host-to-device FIS (SATA 3.x, 10.5.5). */
#define FIS_H2D		0x27u
#define FIS_H2D_COMMAND (1u << 7) /* this FIS carries a command */
#define DEVICE_LBA	(1u << 6)

/* ATA commands (ACS-3, 7.12 and 7.16) and IDENTIFY DEVICE words (7.12.7). */
#define ATA_READ_DMA_EXT   0x25u
#define ATA_IDENTIFY	   0xecu
#define ID_MODEL	   27
#define ID_FEATURES_83	   83
#define ID_LBA48	   (1u << 10)
#define ID_SECTORS48	   100
#define ID_SECTOR_SIZE	   106
#define ID_SS_VALID_MASK   0xc000u
#define ID_SS_VALID	   0x4000u
#define ID_SS_LONG_LOGICAL (1u << 12) /* logical sectors larger than 512 bytes */
#define SECTOR_SIZE	   512u
#define BOUNCE_SECTORS	   (PMM_PAGE_SIZE / SECTOR_SIZE)
#define MAX_LBA48	   (1ul << 48)

/* Time limits (the specification allows 500 ms for a port to stop, 10.1.2; BIOS
 * handoff may take 2 s, 10.6.3). */
#define STOP_MS	   500u
#define HANDOFF_MS 2000u
#define READY_MS   1000u
#define COMMAND_MS 5000u

static u32 rd(uptr base, u32 reg)
{
	return mmio_read32(base + reg);
}

static void wr(uptr base, u32 reg, u32 v)
{
	mmio_write32(base + reg, v);
}

/* Wait until (reg & mask) == want, at most ms milliseconds. */
static bool wait_reg(uptr base, u32 reg, u32 mask, u32 want, u32 ms)
{
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * ms;

	while ((rd(base, reg) & mask) != want)
		if (hal_counter() - start > limit)
			return false;
	return true;
}

/* Stop command processing and FIS receive (10.1.2). */
static bool port_stop(uptr port)
{
	wr(port, PX_CMD, rd(port, PX_CMD) & ~CMD_ST);
	if (!wait_reg(port, PX_CMD, CMD_CR, 0, STOP_MS))
		return false;
	wr(port, PX_CMD, rd(port, PX_CMD) & ~CMD_FRE);
	return wait_reg(port, PX_CMD, CMD_FR, 0, STOP_MS);
}

/* Fill command slot 0 for one command that moves bytes from the device into the bounce
 * page (the driver never writes to the disk). */
static void build(struct ahci_disk *d, u8 command, u64 lba, u32 sectors, u32 bytes)
{
	u8 *ct = d->mem + MEM_CT;
	u8 *fis = ct + CT_CFIS;
	u32 *prd = (u32 *)(ct + CT_PRDT);
	u32 *hdr = (u32 *)(d->mem + MEM_CLB);
	u64 table = (u64)(uptr)ct, buf = (u64)(uptr)d->bounce;

	memset(ct, 0, CT_PRDT + 16);
	fis[0] = FIS_H2D;
	fis[1] = FIS_H2D_COMMAND;
	fis[2] = command;
	fis[4] = (u8)lba;
	fis[5] = (u8)(lba >> 8);
	fis[6] = (u8)(lba >> 16);
	fis[7] = command == ATA_IDENTIFY ? 0 : DEVICE_LBA;
	fis[8] = (u8)(lba >> 24);
	fis[9] = (u8)(lba >> 32);
	fis[10] = (u8)(lba >> 40);
	fis[12] = (u8)sectors;
	fis[13] = (u8)(sectors >> 8);

	prd[0] = (u32)buf;
	prd[1] = (u32)(buf >> 32);
	prd[3] = bytes - 1; /* byte count minus one; no interrupt (bit 31 clear) */

	hdr[0] = CH_CFL_DWORDS | CH_PRDTL_ONE; /* write bit (6) clear: device to memory */
	hdr[1] = 0;			       /* bytes transferred, filled in by the HBA */
	hdr[2] = (u32)table;
	hdr[3] = (u32)(table >> 32);
}

/*
 * Run the command in slot 0 and check it moved exactly bytes. On any failure the port
 * is stopped and marked failed: a device that misbehaves once is not trusted again.
 */
static bool run(struct ahci_disk *d, u32 bytes)
{
	uptr port = d->port;
	const u32 *hdr = (const u32 *)(d->mem + MEM_CLB);
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * COMMAND_MS;
	bool ok = true;

	if (d->failed || !wait_reg(port, PX_TFD, TFD_BSY | TFD_DRQ, 0, READY_MS))
		ok = false;
	if (ok) {
		wr(port, PX_IS, ALL_BITS);
		wr(port, PX_CI, 1);
		while (rd(port, PX_CI) & 1) {
			if ((rd(port, PX_IS) & IS_TFES) || hal_counter() - start > limit) {
				ok = false;
				break;
			}
		}
	}
	ok = ok && !(rd(port, PX_TFD) & (TFD_ERR | TFD_BSY | TFD_DRQ)) && hdr[1] == bytes;
	if (!ok) {
		d->failed = true;
		port_stop(port);
	}
	return ok;
}

static int ahci_read(void *ctx, u64 sector, void *buf, u32 count)
{
	struct ahci_disk *d = ctx;
	u8 *dst = buf;

	/* The block layer checks the range too; checked again here, as this goes to DMA. */
	if (count == 0 || sector >= d->blk.sectors || count > d->blk.sectors - sector)
		return -1;
	while (count > 0) {
		u32 n = count < BOUNCE_SECTORS ? count : BOUNCE_SECTORS;
		u32 bytes = n * SECTOR_SIZE;

		build(d, ATA_READ_DMA_EXT, sector, n, bytes);
		if (!run(d, bytes))
			return -1;
		memcpy(dst, d->bounce, bytes);
		dst += bytes;
		sector += n;
		count -= n;
	}
	return 0;
}

/* The driver is read-only: the block layer refuses writes first (read_only). */
static int ahci_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1;
}

static u16 id_word(const u8 *id, u32 w)
{
	return (u16)(id[2 * w] | id[2 * w + 1] << 8);
}

/* Read IDENTIFY DEVICE and accept only LBA48 disks with 512-byte logical sectors. */
static bool identify(struct ahci_disk *d)
{
	build(d, ATA_IDENTIFY, 0, 0, SECTOR_SIZE);
	if (!run(d, SECTOR_SIZE))
		return false;
	const u8 *id = d->bounce;
	u16 ss = id_word(id, ID_SECTOR_SIZE);
	u64 sectors = 0;

	if (!(id_word(id, ID_FEATURES_83) & ID_LBA48))
		return false;
	if ((ss & ID_SS_VALID_MASK) == ID_SS_VALID && (ss & ID_SS_LONG_LOGICAL))
		return false;
	for (u32 i = 0; i < 4; i++)
		sectors |= (u64)id_word(id, ID_SECTORS48 + i) << (16 * i);
	if (sectors == 0 || sectors > MAX_LBA48)
		return false;
	d->blk.sectors = sectors;

	/* The model name: two characters per word, high byte first; only printable ASCII
	 * is kept, so the name is safe to show. */
	u32 n = 0;

	for (u32 i = 0; i < AHCI_MODEL_LEN; i++) {
		u8 c = id[2 * ID_MODEL + (i ^ 1)];

		d->model[n++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
	}
	while (n > 0 && d->model[n - 1] == ' ')
		n--;
	d->model[n] = '\0';
	return true;
}

/* Stop the port, then give its pages back: once stopped, the device no longer uses them. */
static bool port_release(struct ahci_disk *d)
{
	port_stop(d->port);
	if (d->mem)
		pmm_free_page((uptr)d->mem);
	if (d->bounce)
		pmm_free_page((uptr)d->bounce);
	d->mem = d->bounce = NULL;
	return false;
}

/* Set up port p for commands. False if there is no usable disk on it. */
static bool port_init(struct ahci_disk *d, uptr hba, u32 p, bool dma64)
{
	uptr port = hba + HBA_PORT_BASE + p * HBA_PORT_SIZE;

	if ((rd(port, PX_SSTS) & SSTS_DET_MASK) != SSTS_DET_PRESENT)
		return false;
	*d = (struct ahci_disk){.port = port, .dma64 = dma64};
	if (!port_stop(port))
		return false;

	d->mem = (u8 *)pmm_alloc_page();
	d->bounce = (u8 *)pmm_alloc_page();
	u64 top =
	    (u64)(uptr)d->mem > (u64)(uptr)d->bounce ? (u64)(uptr)d->mem : (u64)(uptr)d->bounce;

	/* Without 64-bit addressing the device can only reach the first 4 GiB. */
	if (!d->mem || !d->bounce || (!dma64 && top + PMM_PAGE_SIZE > (1ul << 32)))
		return port_release(d);
	memset(d->mem, 0, PMM_PAGE_SIZE);
	memset(d->bounce, 0, PMM_PAGE_SIZE);

	u64 clb = (u64)(uptr)(d->mem + MEM_CLB), fb = (u64)(uptr)(d->mem + MEM_FB);

	wr(port, PX_CLB, (u32)clb);
	wr(port, PX_CLBU, (u32)(clb >> 32));
	wr(port, PX_FB, (u32)fb);
	wr(port, PX_FBU, (u32)(fb >> 32));
	wr(port, PX_IE, 0);
	wr(port, PX_SERR, ALL_BITS);
	wr(port, PX_IS, ALL_BITS);
	wr(port, PX_CMD, rd(port, PX_CMD) | CMD_SUD | CMD_POD | CMD_FRE);
	if (!wait_reg(port, PX_TFD, TFD_BSY | TFD_DRQ, 0, READY_MS))
		return port_release(d);
	/*
	 * Only now is the signature known: the HBA takes it from the device's first D2H
	 * Register FIS, which needs FIS receive on (10.3.1). Firmware has usually done this
	 * already, but a kernel started without firmware has not. A disk only, not ATAPI or
	 * a port multiplier.
	 */
	if (rd(port, PX_SIG) != SIG_ATA)
		return port_release(d);
	wr(port, PX_CMD, rd(port, PX_CMD) | CMD_ST);

	d->blk.sector_size = SECTOR_SIZE;
	d->blk.read_only = true;
	d->blk.ctx = d;
	d->blk.read = ahci_read;
	d->blk.write = ahci_write;
	if (!identify(d))
		return port_release(d);
	return true;
}

int ahci_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct ahci_disk *out,
	       int max)
{
	u32 bar = pci_read32(pci, PCI_BAR5);
	u64 abar = bar & ~(u64)(ABAR_ALIGN - 1);

	/* A memory BAR (bit 0 clear), 32-bit (2.1.11), 8 KiB aligned, not 0. */
	if ((bar & 1u) || abar == 0 || !map(abar, ABAR_SIZE))
		return -1;

	/* Memory decoding and bus mastering for this device only; its INTx line off. */
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND,
		    cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER | PCI_COMMAND_INTX_DISABLE);

	uptr hba = (uptr)abar;

	/* Take the controller from the firmware if it supports handing it over (10.6.3). */
	if (rd(hba, HBA_CAP2) & CAP2_BOH) {
		wr(hba, HBA_BOHC, rd(hba, HBA_BOHC) | BOHC_OOS);
		if (!wait_reg(hba, HBA_BOHC, BOHC_BOS, 0, HANDOFF_MS))
			return -1;
	}
	wr(hba, HBA_GHC, (rd(hba, HBA_GHC) | GHC_AE) & ~GHC_IE);

	bool dma64 = rd(hba, HBA_CAP) & CAP_S64A;
	u32 implemented = rd(hba, HBA_PI);
	int n = 0;

	for (u32 p = 0; p < HBA_PORTS && n < max; p++) {
		if (!(implemented & (1u << p)) || !port_init(&out[n], hba, p, dma64))
			continue;
		out[n].name[0] = 'a';
		out[n].name[1] = 'h';
		out[n].name[2] = 'c';
		out[n].name[3] = 'i';
		out[n].name[4] = (char)('0' + n);
		out[n].name[5] = '\0';
		out[n].blk.name = out[n].name;
		n++;
	}
	return n;
}
